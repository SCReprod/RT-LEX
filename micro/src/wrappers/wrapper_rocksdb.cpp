#include "engine/storage_engine.hpp"
#include <rocksdb/db.h>
#include <rocksdb/options.h>
#include <rocksdb/write_batch.h>
#include <rocksdb/table.h>
#include <rocksdb/filter_policy.h>
#include <rocksdb/slice_transform.h>
#include <filesystem>
#include <memory>
#include <string>

namespace fs = std::filesystem;

namespace rtlex_bench {

// Big-endian 转换，确保 key 排序正确
inline uint64_t to_be64(uint64_t host) { return __builtin_bswap64(host); }

// WriteBatch 配置
static constexpr size_t BATCH_SIZE_THRESHOLD = 4 * 1024 * 1024;  // 4MB
static constexpr size_t BATCH_COUNT_THRESHOLD = 1000;            // 或 1000 条

class RocksDBEngine : public StorageEngine {
public:
    void init(const std::string& path, EngineMode mode) override {
        db_path_ = path;
        fs::create_directories(path);
        
        rocksdb::Options options;
        options.create_if_missing = (mode != EngineMode::Read);
        
        // 保留 LZ4 压缩，这在普通闪存介质上依然是好东西（节省 I/O 带宽）
        options.compression = rocksdb::kLZ4Compression; 
        
        // 关闭 Direct I/O，将范围查询的预读交给 OS Page Cache
        options.use_direct_reads = false; 
        options.use_direct_io_for_flush_and_compaction = false;
        
        // 性能优化配置 (写吞吐保障)
        options.write_buffer_size = 64 * 1024 * 1024;           // 64MB memtable
        options.max_write_buffer_number = 3;                     // 3 个 memtable
        options.min_write_buffer_number_to_merge = 1;
        options.level0_file_num_compaction_trigger = 4;
        options.level0_slowdown_writes_trigger = 20;
        options.level0_stop_writes_trigger = 36;
        options.max_background_jobs = 4;
        options.bytes_per_sync = 1024 * 1024;                    // 1MB
        
        // 为 Range Query 配置 Block Cache 和 Block Bloom Filter
        rocksdb::BlockBasedTableOptions table_options;
        table_options.block_cache = rocksdb::NewLRUCache(64 * 1024 * 1024);  // 64MB cache，剩下内存留给 OS Page Cache 做预读
        table_options.block_size = 16 * 1024;                    // 16KB block
        
        // 仅保留基础的 Bloom Filter 用于点查加速，不干扰 Seek 定位
        table_options.filter_policy.reset(rocksdb::NewBloomFilterPolicy(10, false));
        table_options.cache_index_and_filter_blocks = true;
        
        options.table_factory.reset(rocksdb::NewBlockBasedTableFactory(table_options));
        
        // WriteOptions 配置 (异步写入)
        write_options_.sync = false;
        write_options_.disableWAL = false;  // 保留 WAL 以保证持久性
        
        if (mode == EngineMode::Read) {
            rocksdb::DB::OpenForReadOnly(options, path, &db_);
        } else {
            rocksdb::DB::Open(options, path, &db_);
        }
        
        batch_ = std::make_unique<rocksdb::WriteBatch>();
    }
    
    void write(const Message& msg) override {
        if (!db_) return;
        
        // Key: topic(变长) + timestamp(8字节BE)
        std::string key = msg.topic;
        uint64_t ts_be = to_be64(msg.timestamp);
        key.append(reinterpret_cast<const char*>(&ts_be), sizeof(ts_be));
        
        rocksdb::Slice value(reinterpret_cast<const char*>(msg.data.data()), 
                             msg.data.size());
        
        // 添加到 WriteBatch
        batch_->Put(key, value);
        batch_size_ += key.size() + msg.data.size();
        batch_count_++;
        total_payload_bytes_.fetch_add(msg.data.size(), std::memory_order_relaxed);
        
        // 达到阈值时刷新
        if (batch_size_ >= BATCH_SIZE_THRESHOLD || batch_count_ >= BATCH_COUNT_THRESHOLD) {
            flush_batch();
        }
    }
    
    size_t range_query(const std::string& topic, 
                       uint64_t start_ts, uint64_t end_ts) override {
        if (!db_) return 0;
        
        // 🚨 已删除 flush_batch(); 修复多线程 Data Race BUG
        // 让 Writer 线程自己控制批量落盘，Reader 只查已提交到 db_ 的数据
        
        std::string start_key = topic;
        uint64_t start_be = to_be64(start_ts);
        start_key.append(reinterpret_cast<const char*>(&start_be), sizeof(start_be));
        
        std::string end_key = topic;
        uint64_t end_be = to_be64(end_ts);
        end_key.append(reinterpret_cast<const char*>(&end_be), sizeof(end_be));
        
        size_t count = 0;
        rocksdb::ReadOptions read_opts;
        read_opts.fill_cache = true;
        read_opts.readahead_size = 2 * 1024 * 1024;  // 2MB 预读，防止频繁 I/O 中断
        
        std::unique_ptr<rocksdb::Iterator> it(db_->NewIterator(read_opts));
        
        for (it->Seek(start_key); it->Valid(); it->Next()) {
            if (it->key().compare(end_key) >= 0) break;
            
            // 验证 topic 前缀
            if (!it->key().starts_with(topic)) break;
            
            // 强制访问数据以避免编译器优化
            auto val = it->value();
            if (val.size() > 0) {
                volatile char c = val.data()[0];
                (void)c;
            }
            count++;
        }
        
        return count;
    }
    
    StorageBreakdown get_storage_breakdown() override {
        StorageBreakdown stats;
        if (!fs::exists(db_path_)) return stats;
        
        size_t sst_size = 0;
        
        for (const auto& entry : fs::recursive_directory_iterator(db_path_)) {
            if (fs::is_directory(entry)) continue;
            
            size_t fsize = fs::file_size(entry);
            std::string ext = entry.path().extension().string();
            stats.total_bytes += fsize;
            
            if (ext == ".sst") {
                sst_size += fsize;
            } else {
                stats.meta_bytes += fsize;
            }
        }
        
        size_t payload = total_payload_bytes_.load();
        if (payload > 0 && sst_size >= payload) {
            stats.data_bytes = payload;
            stats.index_bytes = sst_size - payload;
        } else {
            stats.data_bytes = sst_size;
        }
        
        return stats;
    }
    
    void flush() override {
        if (db_) {
            flush_batch();
            db_->FlushWAL(true);
            rocksdb::FlushOptions flush_opts;
            flush_opts.wait = true;
            db_->Flush(flush_opts);
        }
    }
    
    void close() override {
        if (db_) {
            flush_batch();
            delete db_;
            db_ = nullptr;
        }
    }
    
    std::string name() const override { return "rocksdb"; }
    
private:
    void flush_batch() {
        if (batch_ && batch_count_ > 0) {
            db_->Write(write_options_, batch_.get());
            batch_->Clear();
            batch_size_ = 0;
            batch_count_ = 0;
        }
    }
    
    rocksdb::DB* db_ = nullptr;
    std::string db_path_;
    rocksdb::WriteOptions write_options_;
    std::unique_ptr<rocksdb::WriteBatch> batch_;
    size_t batch_size_ = 0;
    size_t batch_count_ = 0;
};

}  // namespace rtlex_bench
#include "engine/storage_engine.hpp"
#include <rosfs/rosfs.hpp>
#include <filesystem>

namespace fs = std::filesystem;

namespace rtlex_bench {

class RosfsEngine : public StorageEngine {
public:
    void init(const std::string& path, EngineMode mode) override {
        db_path_ = path;
        bool read_only = (mode == EngineMode::Read);
        
        if (!read_only && fs::exists(db_path_)) {
            fs::remove_all(db_path_);
        }
        
        db_.open(db_path_, read_only);
    }
    
    void write(const Message& msg) override {
        // ROSfs 不区分 topic，所有数据写入同一个存储
        std::vector<uint8_t> data(msg.data.begin(), msg.data.end());
        db_.append(msg.timestamp, data);
        total_payload_bytes_.fetch_add(msg.data.size(), std::memory_order_relaxed);
    }
    
    size_t range_query(const std::string& /*topic*/, 
                       uint64_t start_ts, uint64_t end_ts) override {
        size_t count = 0;
        db_.range_query(start_ts, end_ts, [&](const rosfs::Record& rec) {
            volatile size_t s = rec.data.size();
            (void)s;
            count++;
            return true;
        });
        return count;
    }
    
    StorageBreakdown get_storage_breakdown() override {
        auto stats = db_.get_stats();
        StorageBreakdown sb;
        sb.data_bytes = stats.data_file_size;
        sb.index_bytes = stats.index_file_size;
        sb.total_bytes = sb.data_bytes + sb.index_bytes;
        return sb;
    }
    
    void flush() override {}
    
    void close() override {
        db_.close();
    }
    
    std::string name() const override { return "rosfs"; }
    
private:
    rosfs::ROSfsDB db_;
    std::string db_path_;
};

}  // namespace rtlex_bench
#include "engine/storage_engine.hpp"

#define MCAP_IMPLEMENTATION
#include <mcap/writer.hpp>

#include <fstream>
#include <filesystem>
#include <unordered_map>
#include <algorithm>

namespace fs = std::filesystem;

namespace rtlex_bench {

class McapEngine : public StorageEngine {
public:
    void init(const std::string& path, EngineMode mode) override {
        file_path_ = path + "/output.mcap";
        mode_ = mode;
        
        if (mode == EngineMode::Write || mode == EngineMode::ReadWrite) {
            fs::create_directories(path);
            outfile_ = std::make_unique<std::ofstream>(file_path_, std::ios::binary);
            
            mcap::McapWriterOptions opts("");
            opts.noChunking = true;
            opts.noSummaryCRC = true;
            
            writer_ = std::make_unique<mcap::McapWriter>();
            writer_->open(*outfile_, opts);
            
            // 添加默认 schema
            mcap::Schema schema("blob", "octet-stream", "");
            writer_->addSchema(schema);
            default_schema_id_ = schema.id;
        } else {
            // ReadOnly Phase: Build index for fast lookup
            build_index();
        }
    }
    
    void write(const Message& msg) override {
        if (!writer_) return;
        
        // 获取或创建 channel
        mcap::ChannelId channel_id;
        auto it = topic_channels_.find(msg.topic);
        if (it == topic_channels_.end()) {
            mcap::Channel channel(msg.topic, "octet-stream", default_schema_id_);
            writer_->addChannel(channel);
            topic_channels_[msg.topic] = channel.id;
            channel_id = channel.id;
        } else {
            channel_id = it->second;
        }
        
        mcap::Message m;
        m.channelId = channel_id;
        m.logTime = msg.timestamp;
        m.publishTime = msg.timestamp;
        m.data = reinterpret_cast<const std::byte*>(msg.data.data());
        m.dataSize = msg.data.size();
        
        (void)writer_->write(m);  // ignore status in benchmark context
        outfile_->flush();
        
        total_payload_bytes_.fetch_add(msg.data.size(), std::memory_order_relaxed);
    }
    
    size_t range_query(const std::string& topic, 
                       uint64_t start_ts, uint64_t end_ts) override {
        if (mode_ == EngineMode::Read) {
            // Phase 2: ReadOnly (Fast Indexed Search)
            return query_indexed(topic, start_ts, end_ts);
        } else {
            // Phase 3: Mixed (Linear Scan on active file)
            return query_linear_scan(start_ts, end_ts);
        }
    }
    
    StorageBreakdown get_storage_breakdown() override {
        StorageBreakdown stats;
        if (fs::exists(file_path_)) {
            stats.total_bytes = fs::file_size(file_path_);
            size_t payload = total_payload_bytes_.load();
            if (payload > 0) {
                stats.data_bytes = payload;
                stats.meta_bytes = stats.total_bytes - payload;
            } else {
                stats.data_bytes = stats.total_bytes;
            }
        }
        return stats;
    }
    
    void flush() override {
        if (outfile_) outfile_->flush();
    }
    
    void close() override {
        if (writer_) writer_->close();
        if (outfile_) outfile_->close();
    }
    
    std::string name() const override { return "mcap"; }
    
private:
    struct IndexEntry {
        uint64_t timestamp;
        uint64_t offset;
        uint64_t size;
    };
    
    void build_index() {
        std::ifstream ifs(file_path_, std::ios::binary);
        if (!ifs.is_open()) return;
        
        ifs.seekg(8, std::ios::beg);  // Skip magic
        
        while (ifs.peek() != EOF) {
            uint8_t op;
            uint64_t len;
            if (!ifs.read(reinterpret_cast<char*>(&op), 1)) break;
            if (!ifs.read(reinterpret_cast<char*>(&len), 8)) break;
            
            if (op == 0x05) {  // Message
                uint64_t record_start = ifs.tellg();
                
                uint16_t channel_id;
                ifs.read(reinterpret_cast<char*>(&channel_id), 2);
                ifs.seekg(4, std::ios::cur);  // Skip seq
                
                uint64_t ts;
                ifs.read(reinterpret_cast<char*>(&ts), 8);
                
                uint64_t data_offset = record_start + 22;
                uint64_t data_len = len - 22;
                
                // 存储到全局索引
                global_index_.push_back({ts, data_offset, data_len});
                
                ifs.seekg(record_start + len, std::ios::beg);
            } else {
                ifs.seekg(len, std::ios::cur);
            }
        }
        
        // 排序以支持二分查找
        std::sort(global_index_.begin(), global_index_.end(),
            [](const IndexEntry& a, const IndexEntry& b) { return a.timestamp < b.timestamp; });
    }
    
    size_t query_indexed(const std::string& /*topic*/, uint64_t start_ts, uint64_t end_ts) {
        if (global_index_.empty()) return 0;

        auto it = std::lower_bound(global_index_.begin(), global_index_.end(), start_ts, 
            [](const IndexEntry& e, uint64_t val) { return e.timestamp < val; });

        size_t count = 0;
        std::ifstream ifs(file_path_, std::ios::binary);
        if (!ifs.is_open()) return 0;
        std::vector<char> buffer;

        for (; it != global_index_.end(); ++it) {
            if (it->timestamp >= end_ts) break;
            
            if (buffer.size() < it->size) buffer.resize(it->size);
            ifs.seekg(it->offset, std::ios::beg);
            ifs.read(buffer.data(), it->size);
            
            if (it->size > 0) { volatile char c = buffer[0]; (void)c; }
            count++;
        }
        return count;
    }
    
    size_t query_linear_scan(uint64_t start_ts, uint64_t end_ts) {
        std::ifstream ifs(file_path_, std::ios::binary);
        if (!ifs.is_open()) return 0;

        size_t count = 0;
        std::vector<char> buffer;

        ifs.seekg(8, std::ios::beg);  // Skip magic

        while (true) {
            uint8_t op;
            uint64_t len;
            
            if (!ifs.read(reinterpret_cast<char*>(&op), 1)) break;
            if (!ifs.read(reinterpret_cast<char*>(&len), 8)) break;
            
            if (op == 0x05) {  // Message Record
                uint64_t content_start = ifs.tellg();
                
                if (!ifs.seekg(6, std::ios::cur)) break;
                
                uint64_t ts;
                if (!ifs.read(reinterpret_cast<char*>(&ts), 8)) break;
                
                if (ts >= start_ts && ts < end_ts) {
                    if (!ifs.seekg(8, std::ios::cur)) break;
                    
                    uint64_t data_len = len - 22;
                    if (buffer.size() < data_len) buffer.resize(data_len);
                    
                    if (!ifs.read(buffer.data(), data_len)) break;
                    
                    if (data_len > 0) { volatile char c = buffer[0]; (void)c; }
                    count++;
                } else {
                    if (!ifs.seekg(content_start + len, std::ios::beg)) break;
                }
            } else {
                if (!ifs.seekg(len, std::ios::cur)) break;
            }
            
            if (!ifs) break;
        }
        
        return count;
    }
    
    std::string file_path_;
    EngineMode mode_;
    
    std::unique_ptr<std::ofstream> outfile_;
    std::unique_ptr<mcap::McapWriter> writer_;
    mcap::SchemaId default_schema_id_;
    std::unordered_map<std::string, mcap::ChannelId> topic_channels_;
    
    // 全局索引（不区分 topic）
    std::vector<IndexEntry> global_index_;
    std::unordered_map<std::string, std::vector<IndexEntry>> topic_index_;
};

}  // namespace rtlex_bench
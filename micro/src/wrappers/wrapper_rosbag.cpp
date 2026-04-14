#include "engine/storage_engine.hpp"
#include <rosbag/bag.hpp>
#include <filesystem>
#include <fstream>
#include <vector>
#include <cstring>

namespace fs = std::filesystem;

namespace rtlex_bench {

class RosbagEngine : public StorageEngine {
public:
    void init(const std::string& path, EngineMode mode) override {
        bag_path_ = path + ".bag";
        mode_ = mode;
        
        if (mode == EngineMode::Write || mode == EngineMode::ReadWrite) {
            if (fs::exists(bag_path_)) {
                fs::remove(bag_path_);
            }
            bag_.open(bag_path_, rosbag::BagMode::Write);
        } else if (mode == EngineMode::Read) {
            if (!fs::exists(bag_path_)) {
                throw std::runtime_error("Bag file not found: " + bag_path_);
            }
            bag_.open(bag_path_, rosbag::BagMode::Read);
        }
    }
    
    void write(const Message& msg) override {
        bag_.write(msg.topic, msg.timestamp, msg.data.data(), msg.data.size());
        total_payload_bytes_.fetch_add(msg.data.size(), std::memory_order_relaxed);
    }
    
    size_t range_query(const std::string& /*topic*/, 
                       uint64_t start_ts, uint64_t end_ts) override {
        if (mode_ == EngineMode::Read) {
            // ReadOnly: 使用 rosbag 库的查询接口
            size_t count = 0;
            bag_.range_query(start_ts, end_ts, [&](const rosbag::Message& msg) {
                volatile size_t s = msg.data.size();
                (void)s;
                count++;
                return true;
            });
            return count;
        } else {
            // Mixed mode: rosbag 不支持并发读写，暴力扫描 append-only 文件
            return linear_scan_query(start_ts, end_ts);
        }
    }
    
    StorageBreakdown get_storage_breakdown() override {
        StorageBreakdown sb;
        if (fs::exists(bag_path_)) {
            sb.total_bytes = fs::file_size(bag_path_);
            sb.data_bytes = sb.total_bytes;
        }
        return sb;
    }
    
    void flush() override {}
    
    void close() override {
        bag_.close();
    }
    
    std::string name() const override { return "rosbag"; }
    
private:
    // 暴力线性扫描 rosbag 文件（不使用索引）
    size_t linear_scan_query(uint64_t start_ts, uint64_t end_ts) {
        // 先 flush 确保数据可见
        // rosbag 内部会 flush
        
        std::ifstream ifs(bag_path_, std::ios::binary);
        if (!ifs.is_open()) return 0;
        
        size_t count = 0;
        std::vector<char> buffer;
        
        // rosbag v2.0 文件格式:
        // - 文件头: "#ROSBAG V2.0\n" (13 bytes)
        // - Records: [header_len(4)] [header] [data_len(4)] [data]
        
        // 跳过文件头
        char magic[13];
        ifs.read(magic, 13);
        
        while (ifs.peek() != EOF) {
            // 读取 header length
            uint32_t header_len;
            if (!ifs.read(reinterpret_cast<char*>(&header_len), 4)) break;
            
            // 读取 header
            if (buffer.size() < header_len) buffer.resize(header_len);
            if (!ifs.read(buffer.data(), header_len)) break;
            
            // 解析 header 中的字段（key=value 格式）
            // 找 op 字段确定记录类型，找 time 字段获取时间戳
            uint8_t op = 0;
            uint64_t msg_time = 0;
            
            size_t pos = 0;
            while (pos < header_len) {
                uint32_t field_len;
                memcpy(&field_len, buffer.data() + pos, 4);
                pos += 4;
                
                if (pos + field_len > header_len) break;
                
                // 查找 '=' 分隔符
                const char* field_start = buffer.data() + pos;
                const char* eq = static_cast<const char*>(memchr(field_start, '=', field_len));
                if (eq) {
                    size_t key_len = eq - field_start;
                    const char* value = eq + 1;
                    size_t value_len = field_len - key_len - 1;
                    
                    if (key_len == 2 && memcmp(field_start, "op", 2) == 0 && value_len == 1) {
                        op = static_cast<uint8_t>(*value);
                    } else if (key_len == 4 && memcmp(field_start, "time", 4) == 0 && value_len == 8) {
                        // ROS time: sec(4) + nsec(4) -> 转换为纳秒
                        uint32_t sec, nsec;
                        memcpy(&sec, value, 4);
                        memcpy(&nsec, value + 4, 4);
                        msg_time = static_cast<uint64_t>(sec) * 1000000000ULL + nsec;
                    }
                }
                pos += field_len;
            }
            
            // 读取 data length
            uint32_t data_len;
            if (!ifs.read(reinterpret_cast<char*>(&data_len), 4)) break;
            
            // op == 0x02 是 MESSAGE_DATA
            if (op == 0x02 && msg_time >= start_ts && msg_time < end_ts) {
                // 命中，读取数据
                if (buffer.size() < data_len) buffer.resize(data_len);
                if (!ifs.read(buffer.data(), data_len)) break;
                
                // 访问数据确保真正读取
                if (data_len > 0) { volatile char c = buffer[0]; (void)c; }
                count++;
            } else {
                // 跳过数据
                ifs.seekg(data_len, std::ios::cur);
            }
        }
        
        return count;
    }
    
    rosbag::Bag bag_;
    std::string bag_path_;
    EngineMode mode_;
};

}  // namespace rtlex_bench
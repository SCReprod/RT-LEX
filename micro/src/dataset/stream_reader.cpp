#include "dataset/stream_reader.hpp"
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <iostream>
#include <cstring>

namespace fs = std::filesystem;

namespace rtlex_bench {

// ==================== ConvertedDataReader ====================

ConvertedDataReader::ConvertedDataReader(const std::string& converted_dir) 
    : data_dir_(converted_dir) {
    
    // 扫描目录，找到所有 topic 文件
    if (!fs::exists(data_dir_)) {
        std::cerr << "[Error] Data directory not found: " << data_dir_ << std::endl;
        return;
    }
    
    for (const auto& entry : fs::directory_iterator(data_dir_)) {
        if (entry.is_regular_file() && entry.path().extension() == ".bin") {
            topic_files_.push_back(entry.path().string());
        }
    }
    
    std::sort(topic_files_.begin(), topic_files_.end());
    std::cout << "[ConvertedDataReader] Found " << topic_files_.size() 
              << " topic files in " << data_dir_ << std::endl;
}

void ConvertedDataReader::iterate(MessageCallback callback) {
    // 使用优先队列合并多个 topic 文件，按时间顺序输出
    struct MsgWithFile {
        Message msg;
        std::ifstream* file;
        std::string topic_name;
        bool is_fixed;
        uint32_t fixed_size;
        
        bool operator>(const MsgWithFile& other) const {
            return msg.timestamp > other.msg.timestamp;
        }
    };
    
    std::priority_queue<MsgWithFile, std::vector<MsgWithFile>, std::greater<MsgWithFile>> pq;
    std::vector<std::unique_ptr<std::ifstream>> files;
    
    // 打开所有文件，读取第一条消息
    for (const auto& path : topic_files_) {
        auto file = std::make_unique<std::ifstream>(path, std::ios::binary);
        if (!file->is_open()) continue;
        
        // 读取文件头
        // 格式: topic_name_len(4) | topic_name | is_fixed(1) | fixed_size(4) | count(8)
        uint32_t name_len;
        file->read(reinterpret_cast<char*>(&name_len), sizeof(name_len));
        
        std::string topic_name(name_len, '\0');
        file->read(topic_name.data(), name_len);
        
        uint8_t is_fixed;
        file->read(reinterpret_cast<char*>(&is_fixed), sizeof(is_fixed));
        
        uint32_t fixed_size;
        file->read(reinterpret_cast<char*>(&fixed_size), sizeof(fixed_size));
        
        uint64_t count;
        file->read(reinterpret_cast<char*>(&count), sizeof(count));
        
        // 读取第一条消息
        MsgWithFile mwf;
        mwf.topic_name = topic_name;
        mwf.is_fixed = is_fixed;
        mwf.fixed_size = fixed_size;
        
        if (file->read(reinterpret_cast<char*>(&mwf.msg.timestamp), sizeof(uint64_t))) {
            uint32_t data_len;
            file->read(reinterpret_cast<char*>(&data_len), sizeof(data_len));
            mwf.msg.data.resize(data_len);
            file->read(reinterpret_cast<char*>(mwf.msg.data.data()), data_len);
            
            mwf.msg.topic = topic_name;
            mwf.msg.is_fixed_length = is_fixed;
            mwf.msg.fixed_size = fixed_size;
            
            mwf.file = file.get();
            pq.push(mwf);
        }
        
        files.push_back(std::move(file));
    }
    
    // 合并输出
    while (!pq.empty()) {
        MsgWithFile mwf = pq.top();
        pq.pop();
        
        if (!callback(mwf.msg)) {
            break;
        }
        
        // 尝试读取下一条
        Message next_msg;
        if (mwf.file->read(reinterpret_cast<char*>(&next_msg.timestamp), sizeof(uint64_t))) {
            uint32_t data_len;
            mwf.file->read(reinterpret_cast<char*>(&data_len), sizeof(data_len));
            next_msg.data.resize(data_len);
            mwf.file->read(reinterpret_cast<char*>(next_msg.data.data()), data_len);
            
            next_msg.topic = mwf.topic_name;
            next_msg.is_fixed_length = mwf.is_fixed;
            next_msg.fixed_size = mwf.fixed_size;
            
            mwf.msg = next_msg;
            pq.push(mwf);
        }
    }
}

void ConvertedDataReader::iterate_topic(const std::string& topic, MessageCallback callback) {
    // 找到对应的文件
    std::string safe_topic = topic;
    std::replace(safe_topic.begin(), safe_topic.end(), '/', '_');
    std::string file_path = data_dir_ + "/" + safe_topic + ".bin";
    
    std::ifstream file(file_path, std::ios::binary);
    if (!file.is_open()) {
        std::cerr << "[Error] Cannot open topic file: " << file_path << std::endl;
        return;
    }
    
    // 跳过文件头
    uint32_t name_len;
    file.read(reinterpret_cast<char*>(&name_len), sizeof(name_len));
    file.seekg(name_len + 1 + 4 + 8, std::ios::cur);
    
    // 读取消息
    Message msg;
    msg.topic = topic;
    
    while (file.read(reinterpret_cast<char*>(&msg.timestamp), sizeof(uint64_t))) {
        uint32_t data_len;
        file.read(reinterpret_cast<char*>(&data_len), sizeof(data_len));
        msg.data.resize(data_len);
        file.read(reinterpret_cast<char*>(msg.data.data()), data_len);
        
        if (!callback(msg)) {
            break;
        }
    }
}

std::pair<uint64_t, uint64_t> ConvertedDataReader::get_time_range() const {
    uint64_t min_ts = UINT64_MAX;
    uint64_t max_ts = 0;
    
    auto ranges = get_topic_time_ranges();
    for (const auto& [topic, range] : ranges) {
        min_ts = std::min(min_ts, range.first);
        max_ts = std::max(max_ts, range.second);
    }
    
    return {min_ts, max_ts};
}

std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> 
ConvertedDataReader::get_topic_time_ranges() const {
    std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> result;
    
    for (const auto& path : topic_files_) {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) continue;
        
        // 读取文件头
        uint32_t name_len;
        file.read(reinterpret_cast<char*>(&name_len), sizeof(name_len));
        
        std::string topic_name(name_len, '\0');
        file.read(topic_name.data(), name_len);
        
        // 跳过 is_fixed, fixed_size
        file.seekg(1 + 4, std::ios::cur);
        
        uint64_t count;
        file.read(reinterpret_cast<char*>(&count), sizeof(count));
        
        if (count == 0) continue;
        
        // 读取第一个时间戳
        uint64_t first_ts;
        file.read(reinterpret_cast<char*>(&first_ts), sizeof(first_ts));
        
        // 遍历所有消息找最后一个时间戳
        uint64_t last_ts = first_ts;
        uint64_t ts;
        
        // 跳过第一条消息的 data_len 和 data
        uint32_t data_len;
        file.read(reinterpret_cast<char*>(&data_len), sizeof(data_len));
        file.seekg(data_len, std::ios::cur);
        
        // 读取剩余消息的时间戳
        while (file.read(reinterpret_cast<char*>(&ts), sizeof(ts))) {
            last_ts = ts;
            // 跳过 data_len 和 data
            if (!file.read(reinterpret_cast<char*>(&data_len), sizeof(data_len))) break;
            file.seekg(data_len, std::ios::cur);
        }
        
        result[topic_name] = {first_ts, last_ts};
    }
    
    return result;
}

}  // namespace rtlex_bench
#pragma once

#include "common/types.hpp"
#include "topic_metadata.hpp"
#include <string>
#include <memory>
#include <queue>
#include <mutex>
#include <condition_variable>

namespace rtlex_bench {

// 流式数据读取器 - 避免一次性加载整个数据集到内存
class StreamReader {
public:
    StreamReader(const std::string& data_dir, 
                 const std::unordered_map<std::string, TopicInfo>& topic_map,
                 size_t buffer_size = 10000);
    ~StreamReader();
    
    // 开始预取
    void start_prefetch();
    
    // 获取下一条消息（阻塞）
    bool next(Message& msg);
    
    // 检查是否还有数据
    bool has_more() const;
    
    // 获取总消息数（估计）
    size_t estimated_total() const;
    
    // 重置到开始
    void reset();
    
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

// 中间格式文件读取器（从 Python 转换后的数据）
class ConvertedDataReader {
public:
    explicit ConvertedDataReader(const std::string& converted_dir);
    
    // 按时间顺序迭代所有消息
    void iterate(MessageCallback callback);
    
    // 获取指定 topic 的消息
    void iterate_topic(const std::string& topic, MessageCallback callback);
    
    // 获取时间范围
    std::pair<uint64_t, uint64_t> get_time_range() const;
    
    // 获取所有 topic 的时间范围
    std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> 
        get_topic_time_ranges() const;
    
private:
    std::string data_dir_;
    std::vector<std::string> topic_files_;
};

}  // namespace rtlex_bench
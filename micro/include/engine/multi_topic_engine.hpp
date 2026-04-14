#pragma once

#include "storage_engine.hpp"
#include "common/types.hpp"
#include <unordered_map>
#include <memory>
#include <thread>
#include <queue>
#include <mutex>
#include <shared_mutex>
#include <condition_variable>

namespace rtlex_bench {

// RT-LEX 专用：每个 topic 一个独立的写入线程
class MultiTopicEngine {
public:
    MultiTopicEngine(const std::string& base_path,
                     const std::unordered_map<std::string, TopicInfo>& topic_infos);
    ~MultiTopicEngine();
    
    // 注册 topic（必须在写入前调用）
    void register_topic(const TopicInfo& info);
    
    // 异步写入（投递到对应 topic 的队列）
    void write_async(const Message& msg);
    
    // 同步写入
    void write_sync(const Message& msg);
    
    // 范围查询
    size_t range_query(const std::string& topic, 
                       uint64_t start_ts, uint64_t end_ts);
    
    // 等待所有写入完成
    void wait_all_writes();
    
    // 获取存储统计
    StorageBreakdown get_storage_breakdown();
    
    // 关闭
    void close();
    
private:
    struct TopicContext {
        std::unique_ptr<StorageEngine> engine;
        std::queue<Message> write_queue;
        std::mutex queue_mutex;
        std::condition_variable queue_cv;
        std::thread write_thread;
        std::atomic<bool> running{true};
        TopicInfo info;
    };
    
    void topic_write_loop(TopicContext* ctx);
    
    std::string base_path_;
    std::unordered_map<std::string, std::unique_ptr<TopicContext>> topics_;
    mutable std::shared_mutex topics_mutex_;
};

// 传统引擎：所有 topic 共享一个存储（RocksDB, MCAP 等）
class UnifiedTopicEngine {
public:
    UnifiedTopicEngine(std::unique_ptr<StorageEngine> engine);
    
    void write(const Message& msg);
    size_t range_query(const std::string& topic, 
                       uint64_t start_ts, uint64_t end_ts);
    StorageBreakdown get_storage_breakdown();
    void close();
    
private:
    std::unique_ptr<StorageEngine> engine_;
    std::mutex write_mutex_;
};

}  // namespace rtlex_bench
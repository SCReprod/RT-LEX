#pragma once

#include "common/types.hpp"
#include <string>
#include <memory>
#include <atomic>

namespace rtlex_bench {

enum class EngineMode { Write, Read, ReadWrite };

// 存储引擎基类
class StorageEngine {
public:
    virtual ~StorageEngine() = default;
    
    // 初始化
    virtual void init(const std::string& path, EngineMode mode) = 0;
    
    // 写入消息
    virtual void write(const Message& msg) = 0;
    
    // 范围查询（返回结果数量）
    virtual size_t range_query(const std::string& topic, 
                               uint64_t start_ts, uint64_t end_ts) = 0;
    
    // 存储统计
    virtual StorageBreakdown get_storage_breakdown() = 0;
    
    // 刷盘
    virtual void flush() = 0;
    
    // 关闭
    virtual void close() = 0;
    
    // 获取引擎名称
    virtual std::string name() const = 0;
    
    // 获取写入的总字节数
    size_t get_total_payload_bytes() const { 
        return total_payload_bytes_.load(std::memory_order_relaxed); 
    }
    
protected:
    std::atomic<size_t> total_payload_bytes_{0};
};

}  // namespace rtlex_bench
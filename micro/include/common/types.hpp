#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <functional>

namespace rtlex_bench {

// 消息结构
struct Message {
    std::string topic;
    uint64_t timestamp;      // nanoseconds
    std::vector<uint8_t> data;
    bool is_fixed_length;
    uint32_t fixed_size;     // 仅当 is_fixed_length=true 时有效
};

// Topic 元数据
struct TopicInfo {
    std::string name;
    std::string msg_type;
    bool is_fixed_length;
    uint32_t fixed_size;
    uint64_t message_count;
    double frequency_hz;
    double avg_size;
    double size_std;
    double jitter_us;
};

// 查询请求
struct QueryRequest {
    std::string topic;
    uint64_t start_ts;
    uint64_t end_ts;
};

// Benchmark 结果
struct BenchmarkResult {
    std::string engine;
    std::string dataset;
    std::string operation;
    std::string workload_type;
    
    // 时间指标
    double duration_sec = 0.0;
    double throughput_mb_s = 0.0;
    double iops = 0.0;
    
    // 延迟指标 (us)
    double latency_avg_us = 0.0;
    double latency_p50_us = 0.0;
    double latency_p99_us = 0.0;
    double latency_max_us = 0.0;
    
    // 资源指标
    double peak_memory_mb = 0.0;
    double avg_cpu_percent = 0.0;
    double peak_cpu_percent = 0.0;
    
    // 存储指标
    double storage_total_mb = 0.0;
    double storage_data_mb = 0.0;
    double storage_index_mb = 0.0;
    double space_amplification = 0.0;
    
    // Topic 相关
    size_t topic_count = 0;
    size_t total_messages = 0;
    size_t fixed_topic_count = 0;
    size_t variable_topic_count = 0;
};

// 存储空间分解
struct StorageBreakdown {
    size_t total_bytes = 0;
    size_t data_bytes = 0;
    size_t index_bytes = 0;
    size_t meta_bytes = 0;
};

// 访问模式类型
enum class AccessPattern {
    RANDOM_RANGE,           // 随机 range query
    SEQUENTIAL_SCAN,        // 顺序扫描
    LOOP_CLOSURE,           // 回环检测模式
    TEMPORAL_SYNC,          // 时间同步查询
    RECENT_WINDOW,          // 最近窗口查询
    KEYFRAME_ACCESS         // 关键帧访问
};

// Benchmark 模式
enum class BenchmarkMode {
    WRITE_ONLY,             // 纯写
    READ_ONLY,              // 纯读
    MIXED_RW                // 混合读写
};

// 回调类型
using MessageCallback = std::function<bool(const Message&)>;
using QueryCallback = std::function<void(const QueryRequest&, size_t result_count, double latency_us)>;

}  // namespace rtlex_bench
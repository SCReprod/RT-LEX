#pragma once

#include "access_patterns.hpp"
#include <unordered_map>

namespace rtlex_bench {

// SLAM 回环检测模式
// 模拟机器人回到之前访问过的位置，需要查询历史数据进行匹配
class LoopClosurePattern : public AccessPatternGenerator {
public:
    struct Config {
        uint64_t min_ts;
        uint64_t max_ts;
        uint64_t query_window_ns = 500 * 1000 * 1000;  // 500ms 窗口
        double loop_probability = 0.1;  // 10% 概率触发回环
        uint64_t min_loop_gap_ns = 30ULL * 1000 * 1000 * 1000;  // 至少30秒前的数据
        int seed = 42;
    };
    
    explicit LoopClosurePattern(const Config& config);
    std::vector<QueryRequest> generate(size_t count) override;
    std::string name() const override { return "LoopClosure"; }
    
private:
    Config config_;
};

// 多传感器时间同步模式
// 查询某时刻附近多个传感器的数据进行融合
class TemporalSyncPattern : public AccessPatternGenerator {
public:
    struct Config {
        std::vector<std::string> topics;  // 需要同步的 topics
        std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> topic_ranges;
        uint64_t sync_tolerance_ns = 10 * 1000 * 1000;  // 10ms 同步容差
        int seed = 42;
    };
    
    explicit TemporalSyncPattern(const Config& config);
    std::vector<QueryRequest> generate(size_t count) override;
    std::string name() const override { return "TemporalSync"; }
    
private:
    Config config_;
};

// 关键帧访问模式
// SLAM 中关键帧通常按固定间隔或条件触发，访问呈现规律性
class KeyframeAccessPattern : public AccessPatternGenerator {
public:
    struct Config {
        uint64_t min_ts;
        uint64_t max_ts;
        uint64_t keyframe_interval_ns = 500 * 1000 * 1000;  // 0.5s 一个关键帧
        uint64_t query_window_ns = 100 * 1000 * 1000;       // 100ms 查询窗口
        double jitter_ratio = 0.1;  // 10% 时间抖动
        int seed = 42;
    };
    
    explicit KeyframeAccessPattern(const Config& config);
    std::vector<QueryRequest> generate(size_t count) override;
    std::string name() const override { return "KeyframeAccess"; }
    
private:
    Config config_;
};

}  // namespace rtlex_bench
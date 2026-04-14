#include "workload/slam_patterns.hpp"
#include <random>
#include <algorithm>

namespace rtlex_bench {

// ==================== LoopClosurePattern ====================

LoopClosurePattern::LoopClosurePattern(const Config& config) : config_(config) {}

std::vector<QueryRequest> LoopClosurePattern::generate(size_t count) {
    std::vector<QueryRequest> queries;
    queries.reserve(count);
    
    std::mt19937 rng(config_.seed);
    std::uniform_real_distribution<double> loop_prob_dist(0.0, 1.0);
    std::uniform_int_distribution<uint64_t> recent_dist(
        config_.max_ts - config_.query_window_ns * 10, 
        config_.max_ts - config_.query_window_ns);
    
    uint64_t current_ts = config_.min_ts + config_.min_loop_gap_ns;
    
    for (size_t i = 0; i < count; ++i) {
        QueryRequest req;
        req.topic = "";  // 回环检测通常查询图像或点云
        
        if (loop_prob_dist(rng) < config_.loop_probability && 
            current_ts > config_.min_ts + config_.min_loop_gap_ns) {
            // 触发回环：查询很久之前的数据
            std::uniform_int_distribution<uint64_t> old_dist(
                config_.min_ts, 
                current_ts - config_.min_loop_gap_ns);
            req.start_ts = old_dist(rng);
        } else {
            // 正常查询：查询最近的数据
            req.start_ts = recent_dist(rng);
        }
        
        req.end_ts = req.start_ts + config_.query_window_ns;
        queries.push_back(req);
        
        // 模拟时间推进
        current_ts += config_.query_window_ns / 10;
        if (current_ts > config_.max_ts) {
            current_ts = config_.min_ts + config_.min_loop_gap_ns;
        }
    }
    
    return queries;
}

// ==================== TemporalSyncPattern ====================

TemporalSyncPattern::TemporalSyncPattern(const Config& config) : config_(config) {}

std::vector<QueryRequest> TemporalSyncPattern::generate(size_t count) {
    std::vector<QueryRequest> queries;
    
    if (config_.topics.empty()) return queries;
    
    std::mt19937 rng(config_.seed);
    
    // 找到所有 topic 的公共时间范围
    uint64_t common_min = 0;
    uint64_t common_max = UINT64_MAX;
    
    for (const auto& topic : config_.topics) {
        auto it = config_.topic_ranges.find(topic);
        if (it != config_.topic_ranges.end()) {
            common_min = std::max(common_min, it->second.first);
            common_max = std::min(common_max, it->second.second);
        }
    }
    
    if (common_min >= common_max) return queries;
    
    std::uniform_int_distribution<uint64_t> ts_dist(
        common_min, common_max - config_.sync_tolerance_ns);
    
    // 对于每个同步点，为所有 topic 生成查询
    size_t queries_per_sync = config_.topics.size();
    size_t num_syncs = count / queries_per_sync;
    
    for (size_t i = 0; i < num_syncs; ++i) {
        uint64_t sync_ts = ts_dist(rng);
        
        for (const auto& topic : config_.topics) {
            QueryRequest req;
            req.topic = topic;
            req.start_ts = sync_ts;
            req.end_ts = sync_ts + config_.sync_tolerance_ns;
            queries.push_back(req);
        }
    }
    
    return queries;
}

// ==================== KeyframeAccessPattern ====================

KeyframeAccessPattern::KeyframeAccessPattern(const Config& config) : config_(config) {}

std::vector<QueryRequest> KeyframeAccessPattern::generate(size_t count) {
    std::vector<QueryRequest> queries;
    queries.reserve(count);
    
    std::mt19937 rng(config_.seed);
    std::normal_distribution<double> jitter_dist(0.0, 
        config_.keyframe_interval_ns * config_.jitter_ratio);
    
    uint64_t current_kf = config_.min_ts;
    
    while (queries.size() < count && current_kf < config_.max_ts) {
        QueryRequest req;
        req.topic = "";
        
        // 添加抖动
        int64_t jitter = static_cast<int64_t>(jitter_dist(rng));
        uint64_t query_ts = current_kf;
        if (jitter > 0) {
            query_ts += static_cast<uint64_t>(jitter);
        } else if (static_cast<uint64_t>(-jitter) < query_ts) {
            query_ts -= static_cast<uint64_t>(-jitter);
        }
        
        req.start_ts = query_ts;
        req.end_ts = query_ts + config_.query_window_ns;
        
        if (req.end_ts <= config_.max_ts) {
            queries.push_back(req);
        }
        
        current_kf += config_.keyframe_interval_ns;
    }
    
    return queries;
}

}  // namespace rtlex_bench
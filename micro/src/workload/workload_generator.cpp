#include "workload/workload_generator.hpp"
#include <algorithm>

namespace rtlex_bench {

WorkloadGenerator::WorkloadGenerator(
    const Config& config,
    const std::unordered_map<std::string, std::pair<uint64_t, uint64_t>>& topic_ranges)
    : config_(config), topic_ranges_(topic_ranges), rng_(config.random_seed) {}

std::vector<QueryRequest> WorkloadGenerator::generate() {
    switch (config_.pattern) {
        case AccessPattern::RANDOM_RANGE:
            return generate_random_range();
        case AccessPattern::SEQUENTIAL_SCAN:
            return generate_sequential_scan();
        case AccessPattern::RECENT_WINDOW:
            return generate_recent_window();
        default:
            return generate_random_range();
    }
}

std::vector<QueryRequest> WorkloadGenerator::generate_for_topic(const std::string& topic) {
    auto it = topic_ranges_.find(topic);
    if (it == topic_ranges_.end()) {
        return {};
    }
    
    uint64_t min_ts = it->second.first;
    uint64_t max_ts = it->second.second;
    
    if (max_ts <= min_ts + config_.range_duration_ns) {
        return {};
    }
    
    std::vector<QueryRequest> queries;
    queries.reserve(config_.num_queries);
    
    std::uniform_int_distribution<uint64_t> dist(min_ts, max_ts - config_.range_duration_ns);
    
    for (size_t i = 0; i < config_.num_queries; ++i) {
        QueryRequest req;
        req.topic = topic;
        req.start_ts = dist(rng_);
        req.end_ts = req.start_ts + config_.range_duration_ns;
        queries.push_back(req);
    }
    
    return queries;
}

std::vector<QueryRequest> WorkloadGenerator::generate_random_range() {
    std::vector<QueryRequest> queries;
    queries.reserve(config_.num_queries);
    
    // 收集所有 topic
    std::vector<std::string> topics;
    for (const auto& [topic, range] : topic_ranges_) {
        if (range.second > range.first + config_.range_duration_ns) {
            topics.push_back(topic);
        }
    }
    
    if (topics.empty()) return queries;
    
    std::uniform_int_distribution<size_t> topic_dist(0, topics.size() - 1);
    
    for (size_t i = 0; i < config_.num_queries; ++i) {
        const std::string& topic = topics[topic_dist(rng_)];
        auto range = topic_ranges_.at(topic);
        
        std::uniform_int_distribution<uint64_t> ts_dist(
            range.first, range.second - config_.range_duration_ns);
        
        QueryRequest req;
        req.topic = topic;
        req.start_ts = ts_dist(rng_);
        req.end_ts = req.start_ts + config_.range_duration_ns;
        queries.push_back(req);
    }
    
    return queries;
}

std::vector<QueryRequest> WorkloadGenerator::generate_sequential_scan() {
    std::vector<QueryRequest> queries;
    
    // 对每个 topic 生成顺序扫描
    for (const auto& [topic, range] : topic_ranges_) {
        uint64_t current = range.first;
        while (current + config_.range_duration_ns <= range.second && 
               queries.size() < config_.num_queries) {
            QueryRequest req;
            req.topic = topic;
            req.start_ts = current;
            req.end_ts = current + config_.range_duration_ns;
            queries.push_back(req);
            
            current += config_.range_duration_ns / 2;  // 50% 重叠
        }
    }
    
    return queries;
}

std::vector<QueryRequest> WorkloadGenerator::generate_recent_window() {
    std::vector<QueryRequest> queries;
    queries.reserve(config_.num_queries);
    
    // 找到全局最大时间戳
    uint64_t global_max_ts = 0;
    for (const auto& [topic, range] : topic_ranges_) {
        global_max_ts = std::max(global_max_ts, range.second);
    }
    
    // 最近窗口：最后 10% 的时间范围
    uint64_t global_min_ts = UINT64_MAX;
    for (const auto& [topic, range] : topic_ranges_) {
        global_min_ts = std::min(global_min_ts, range.first);
    }
    
    uint64_t total_duration = global_max_ts - global_min_ts;
    uint64_t recent_start = global_max_ts - total_duration / 10;
    
    std::vector<std::string> topics;
    for (const auto& [topic, range] : topic_ranges_) {
        if (range.second > recent_start) {
            topics.push_back(topic);
        }
    }
    
    if (topics.empty()) return generate_random_range();
    
    std::uniform_int_distribution<size_t> topic_dist(0, topics.size() - 1);
    
    for (size_t i = 0; i < config_.num_queries; ++i) {
        const std::string& topic = topics[topic_dist(rng_)];
        auto range = topic_ranges_.at(topic);
        
        uint64_t query_start = std::max(range.first, recent_start);
        if (query_start + config_.range_duration_ns > range.second) {
            query_start = range.second - config_.range_duration_ns;
        }
        
        std::uniform_int_distribution<uint64_t> ts_dist(
            query_start, range.second - config_.range_duration_ns);
        
        QueryRequest req;
        req.topic = topic;
        req.start_ts = ts_dist(rng_);
        req.end_ts = req.start_ts + config_.range_duration_ns;
        queries.push_back(req);
    }
    
    return queries;
}

}  // namespace rtlex_bench
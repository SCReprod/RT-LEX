#pragma once

#include "common/types.hpp"
#include <vector>
#include <random>
#include <memory>

namespace rtlex_bench {

class WorkloadGenerator {
public:
    struct Config {
        AccessPattern pattern = AccessPattern::RANDOM_RANGE;
        size_t num_queries = 10000;
        uint64_t range_duration_ns = 100 * 1000 * 1000;  // 100ms
        double hotspot_ratio = 0.2;  // 20% 数据承受 80% 查询
        int random_seed = 42;
    };
    
    WorkloadGenerator(const Config& config,
                      const std::unordered_map<std::string, std::pair<uint64_t, uint64_t>>& topic_ranges);
    
    // 生成查询负载
    std::vector<QueryRequest> generate();
    
    // 生成特定 topic 的查询
    std::vector<QueryRequest> generate_for_topic(const std::string& topic);
    
private:
    Config config_;
    std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> topic_ranges_;
    std::mt19937 rng_;
    
    std::vector<QueryRequest> generate_random_range();
    std::vector<QueryRequest> generate_sequential_scan();
    std::vector<QueryRequest> generate_recent_window();
};

}  // namespace rtlex_bench
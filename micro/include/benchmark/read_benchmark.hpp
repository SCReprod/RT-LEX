#pragma once

#include "common/types.hpp"
#include "common/memory_monitor.hpp"
#include "common/cpu_monitor.hpp"
#include "workload/workload_generator.hpp"
#include "engine/storage_engine.hpp"
#include <vector>

namespace rtlex_bench {

class ReadBenchmark {
public:
    struct Config {
        std::string engine_name;
        std::string data_path;
        int num_threads = 4;
        AccessPattern pattern = AccessPattern::LOOP_CLOSURE;
        size_t num_queries = 10000;
        uint64_t query_range_ns = 100 * 1000 * 1000;
        std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> topic_ranges;
        std::unordered_map<std::string, TopicInfo> topic_infos;
    };
    
    explicit ReadBenchmark(const Config& config);
    
    BenchmarkResult run();
    
private:
    void run_threaded_queries(StorageEngine* engine,
                              const std::vector<QueryRequest>& queries,
                              std::vector<double>& latencies);
    
    Config config_;
    std::unique_ptr<MemoryMonitor> mem_monitor_;
    std::unique_ptr<CpuMonitor> cpu_monitor_;
};

}  // namespace rtlex_bench
#pragma once

#include "common/types.hpp"
#include "common/memory_monitor.hpp"
#include "common/cpu_monitor.hpp"
#include "dataset/stream_reader.hpp"
#include "engine/multi_topic_engine.hpp"
#include <atomic>

namespace rtlex_bench {

class MixedBenchmark {
public:
    struct Config {
        std::string engine_name;
        std::string output_path;
        int read_threads = 4;
        AccessPattern pattern = AccessPattern::RECENT_WINDOW;
        uint64_t query_range_ns = 100 * 1000 * 1000;
        std::unordered_map<std::string, TopicInfo> topic_infos;
    };
    
    MixedBenchmark(const Config& config, ConvertedDataReader* reader);
    
    BenchmarkResult run();
    
private:
    void writer_thread_func();
    void reader_thread_func(int thread_id, std::vector<double>& latencies);
    
    Config config_;
    ConvertedDataReader* reader_;
    
    std::atomic<bool> writer_done_{false};
    std::atomic<uint64_t> max_written_ts_{0};
    std::atomic<uint64_t> min_ts_{UINT64_MAX};
    
    // 用于 RT-LEX 的多 topic 引擎
    std::unique_ptr<MultiTopicEngine> multi_engine_;
    // 用于其他引擎的统一引擎
    std::unique_ptr<UnifiedTopicEngine> unified_engine_;
    
    std::unique_ptr<MemoryMonitor> mem_monitor_;
    std::unique_ptr<CpuMonitor> cpu_monitor_;
};

}  // namespace rtlex_bench
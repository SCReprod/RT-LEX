#pragma once

#include "common/types.hpp"
#include "dataset/stream_reader.hpp"
#include "workload/workload_generator.hpp"
#include "engine/storage_engine.hpp"
#include <string>
#include <memory>

namespace rtlex_bench {

struct BenchmarkConfig {
    std::string engine_name;
    std::string dataset_path;
    std::string dataset_name;
    std::string topic_meta_path;
    std::string output_dir;
    
    BenchmarkMode mode = BenchmarkMode::WRITE_ONLY;
    AccessPattern access_pattern = AccessPattern::LOOP_CLOSURE;
    
    // 读取参数
    int read_threads = 4;
    size_t num_queries = 10000;
    uint64_t query_range_ns = 100 * 1000 * 1000;  // 100ms
    
    // 混合读写参数
    int write_threads = 1;  // 对于 RT-LEX，每个 topic 一个
    
    // 资源监控
    bool enable_cpu_monitor = true;
    bool enable_memory_monitor = true;
};

class BenchmarkRunner {
public:
    explicit BenchmarkRunner(const BenchmarkConfig& config);
    ~BenchmarkRunner();
    
    // 运行 benchmark
    BenchmarkResult run();
    
private:
    BenchmarkResult run_write_only();
    BenchmarkResult run_read_only();
    BenchmarkResult run_mixed();
    
    void setup_engine();
    void load_topic_metadata();
    void prepare_workload();
    
    BenchmarkConfig config_;
    std::vector<TopicInfo> topics_;
    std::unordered_map<std::string, TopicInfo> topic_map_;
    std::unique_ptr<ConvertedDataReader> data_reader_;
};

}  // namespace rtlex_bench
#pragma once

#include "common/types.hpp"
#include "common/memory_monitor.hpp"
#include "common/cpu_monitor.hpp"
#include "dataset/stream_reader.hpp"
#include "engine/multi_topic_engine.hpp"
#include <memory>

namespace rtlex_bench {

class WriteBenchmark {
public:
    struct Config {
        std::string engine_name;
        std::string output_path;
        bool use_multi_topic;  // RT-LEX: true, Others: false
        std::unordered_map<std::string, TopicInfo> topic_infos;
    };
    
    WriteBenchmark(const Config& config, ConvertedDataReader* reader);
    
    BenchmarkResult run();
    
private:
    Config config_;
    ConvertedDataReader* reader_;
    
    std::unique_ptr<MemoryMonitor> mem_monitor_;
    std::unique_ptr<CpuMonitor> cpu_monitor_;
};

}  // namespace rtlex_bench
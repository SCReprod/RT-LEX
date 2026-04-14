#include "benchmark/benchmark_runner.hpp"
#include "benchmark/write_benchmark.hpp"
#include "benchmark/read_benchmark.hpp"
#include "benchmark/mixed_benchmark.hpp"
#include "common/result_logger.hpp"
#include "engine/engine_factory.hpp"
#include <iostream>
#include <filesystem>

namespace fs = std::filesystem;

namespace rtlex_bench {

BenchmarkRunner::BenchmarkRunner(const BenchmarkConfig& config) : config_(config) {
    // 设置输出目录
    ResultLogger::instance().set_output_dir(config.output_dir);
    
    // 加载 topic 元数据
    load_topic_metadata();
    
    // 初始化数据读取器
    data_reader_ = std::make_unique<ConvertedDataReader>(config.dataset_path);
}

BenchmarkRunner::~BenchmarkRunner() = default;

void BenchmarkRunner::load_topic_metadata() {
    topics_ = TopicMetadataLoader::load_from_csv(config_.topic_meta_path);
    topic_map_ = TopicMetadataLoader::build_topic_map(topics_);
    
    std::cout << "[BenchmarkRunner] Loaded " << topics_.size() << " topics\n";
    std::cout << "  - Fixed: " << TopicMetadataLoader::get_fixed_topics(topics_).size() << "\n";
    std::cout << "  - Variable: " << TopicMetadataLoader::get_variable_topics(topics_).size() << "\n";
}

BenchmarkResult BenchmarkRunner::run() {
    std::cout << "\n========================================\n";
    std::cout << "Running Benchmark:\n";
    std::cout << "  Engine: " << config_.engine_name << "\n";
    std::cout << "  Dataset: " << config_.dataset_name << "\n";
    std::cout << "  Mode: ";
    
    BenchmarkResult result;
    
    switch (config_.mode) {
        case BenchmarkMode::WRITE_ONLY:
            std::cout << "Write-Only\n";
            result = run_write_only();
            break;
        case BenchmarkMode::READ_ONLY:
            std::cout << "Read-Only\n";
            result = run_read_only();
            break;
        case BenchmarkMode::MIXED_RW:
            std::cout << "Mixed Read-Write\n";
            result = run_mixed();
            break;
    }
    
    // [Fix] 显式填充 Dataset Name，防止 CSV 中该列为空
    result.dataset = config_.dataset_name;

    std::cout << "========================================\n\n";
    
    // 记录结果
    ResultLogger::instance().log_result(result);
    
    return result;
}

BenchmarkResult BenchmarkRunner::run_write_only() {
    std::string output_path = config_.output_dir + "/db_" + config_.engine_name + "_" + config_.dataset_name;
    
    // 清理旧数据
    if (fs::exists(output_path)) {
        fs::remove_all(output_path);
    }
    
    WriteBenchmark::Config write_config;
    write_config.engine_name = config_.engine_name;
    write_config.output_path = output_path;
    write_config.use_multi_topic = EngineFactory::is_multi_topic_engine(config_.engine_name);
    write_config.topic_infos = topic_map_;
    
    WriteBenchmark benchmark(write_config, data_reader_.get());
    return benchmark.run();
}

BenchmarkResult BenchmarkRunner::run_read_only() {
    // 假设数据已经写入
    std::string data_path = config_.output_dir + "/db_" + config_.engine_name + "_" + config_.dataset_name;
    
    // 检查数据是否存在（兼容不同引擎的存储方式）
    bool data_exists = fs::exists(data_path);
    if (!data_exists) {
        // rosbag 使用 .bag 文件
        data_exists = fs::exists(data_path + ".bag");
    }
    if (!data_exists) {
        // mcap 使用子目录
        data_exists = fs::exists(data_path + "/output.mcap");
    }
    
    if (!data_exists) {
        std::cerr << "[Error] Data not found at " << data_path << ". Run write benchmark first.\n";
        return {};
    }
    
    ReadBenchmark::Config read_config;
    read_config.engine_name = config_.engine_name;
    read_config.data_path = data_path;
    read_config.num_threads = config_.read_threads;
    read_config.pattern = config_.access_pattern;
    read_config.num_queries = config_.num_queries;
    read_config.query_range_ns = config_.query_range_ns;
    read_config.topic_ranges = data_reader_->get_topic_time_ranges();
    read_config.topic_infos = topic_map_;
    
    ReadBenchmark benchmark(read_config);
    return benchmark.run();
}

BenchmarkResult BenchmarkRunner::run_mixed() {
    std::string output_path = config_.output_dir + "/db_mixed_" + config_.engine_name + "_" + config_.dataset_name;
    
    if (fs::exists(output_path)) {
        fs::remove_all(output_path);
    }
    
    MixedBenchmark::Config mixed_config;
    mixed_config.engine_name = config_.engine_name;
    mixed_config.output_path = output_path;
    mixed_config.read_threads = config_.read_threads;
    mixed_config.pattern = config_.access_pattern;
    mixed_config.query_range_ns = config_.query_range_ns;
    mixed_config.topic_infos = topic_map_;
    
    MixedBenchmark benchmark(mixed_config, data_reader_.get());
    return benchmark.run();
}

}  // namespace rtlex_bench
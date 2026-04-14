#include "benchmark/read_benchmark.hpp"
#include "engine/engine_factory.hpp"
#include "workload/slam_patterns.hpp"
#include "common/timer.hpp"
#include <thread>
#include <future>
#include <algorithm>
#include <numeric>
#include <iostream>

namespace rtlex_bench {

ReadBenchmark::ReadBenchmark(const Config& config) : config_(config) {
    mem_monitor_ = std::make_unique<MemoryMonitor>();
    cpu_monitor_ = std::make_unique<CpuMonitor>();
}

BenchmarkResult ReadBenchmark::run() {
    BenchmarkResult result;
    result.engine = config_.engine_name;
    result.operation = "ReadOnly-T" + std::to_string(config_.num_threads);
    
    // 生成查询负载
    std::vector<QueryRequest> queries;
    
    switch (config_.pattern) {
        case AccessPattern::LOOP_CLOSURE: {
            // 找到全局时间范围
            uint64_t min_ts = UINT64_MAX, max_ts = 0;
            for (const auto& [topic, range] : config_.topic_ranges) {
                min_ts = std::min(min_ts, range.first);
                max_ts = std::max(max_ts, range.second);
            }
            
            LoopClosurePattern::Config lc_config;
            lc_config.min_ts = min_ts;
            lc_config.max_ts = max_ts;
            lc_config.query_window_ns = config_.query_range_ns;
            
            LoopClosurePattern pattern(lc_config);
            queries = pattern.generate(config_.num_queries);
            result.workload_type = "LoopClosure";
            break;
        }
        case AccessPattern::TEMPORAL_SYNC: {
            std::vector<std::string> topics;
            for (const auto& [name, info] : config_.topic_infos) {
                topics.push_back(name);
                if (topics.size() >= 5) break;  // 最多选5个 topic 做同步
            }
            
            TemporalSyncPattern::Config ts_config;
            ts_config.topics = topics;
            ts_config.topic_ranges = config_.topic_ranges;
            ts_config.sync_tolerance_ns = config_.query_range_ns;
            
            TemporalSyncPattern pattern(ts_config);
            queries = pattern.generate(config_.num_queries);
            result.workload_type = "TemporalSync";
            break;
        }
        case AccessPattern::RECENT_WINDOW: {
            WorkloadGenerator::Config wg_config;
            wg_config.pattern = config_.pattern;
            wg_config.num_queries = config_.num_queries;
            wg_config.range_duration_ns = config_.query_range_ns;
            
            WorkloadGenerator generator(wg_config, config_.topic_ranges);
            queries = generator.generate();
            result.workload_type = "RecentWindow";
            break;
        }
        case AccessPattern::RANDOM_RANGE:
        default: {
            WorkloadGenerator::Config wg_config;
            wg_config.pattern = config_.pattern;
            wg_config.num_queries = config_.num_queries;
            wg_config.range_duration_ns = config_.query_range_ns;
            
            WorkloadGenerator generator(wg_config, config_.topic_ranges);
            queries = generator.generate();
            result.workload_type = "RandomRange";
            break;
        }
    }
    
    // 为没有指定 topic 的查询分配 topic
    std::vector<std::string> all_topics;
    for (const auto& [name, info] : config_.topic_infos) {
        all_topics.push_back(name);
    }
    
    std::mt19937 rng(42);
    for (auto& q : queries) {
        if (q.topic.empty() && !all_topics.empty()) {
            q.topic = all_topics[rng() % all_topics.size()];
        }
    }
    
    std::cout << "  Generated " << queries.size() << " queries with pattern: " 
              << result.workload_type << "\n";
    
    // 打开引擎
    auto engine = EngineFactory::create(config_.engine_name);
    engine->init(config_.data_path, EngineMode::Read);
    
    mem_monitor_->set_baseline();
    mem_monitor_->start();
    cpu_monitor_->start();
    
    // 执行查询
    std::vector<double> all_latencies;
    run_threaded_queries(engine.get(), queries, all_latencies);
    
    cpu_monitor_->stop();
    mem_monitor_->stop();
    
    engine->close();
    
    // 计算延迟统计
    if (!all_latencies.empty()) {
        std::sort(all_latencies.begin(), all_latencies.end());
        
        result.latency_avg_us = std::accumulate(all_latencies.begin(), all_latencies.end(), 0.0) 
                                / all_latencies.size();
        result.latency_p50_us = all_latencies[all_latencies.size() * 50 / 100];
        result.latency_p99_us = all_latencies[all_latencies.size() * 99 / 100];
        result.latency_max_us = all_latencies.back();
    }
    
    result.total_messages = queries.size();
    result.iops = queries.size() / (all_latencies.empty() ? 1.0 : 
        (std::accumulate(all_latencies.begin(), all_latencies.end(), 0.0) / 1e6));
    result.peak_memory_mb = mem_monitor_->get_delta_rss_mb();
    result.avg_cpu_percent = cpu_monitor_->get_avg_cpu_percent();
    result.peak_cpu_percent = cpu_monitor_->get_peak_cpu_percent();
    
    // 填充 topic 统计
    result.topic_count = config_.topic_infos.size();
    result.fixed_topic_count = 0;
    result.variable_topic_count = 0;
    for (const auto& [name, info] : config_.topic_infos) {
        if (info.is_fixed_length) {
            result.fixed_topic_count++;
        } else {
            result.variable_topic_count++;
        }
    }
    
    return result;
}

void ReadBenchmark::run_threaded_queries(StorageEngine* engine,
                                          const std::vector<QueryRequest>& queries,
                                          std::vector<double>& latencies) {
    size_t queries_per_thread = queries.size() / config_.num_threads;
    
    std::vector<std::future<std::vector<double>>> futures;
    
    for (int t = 0; t < config_.num_threads; ++t) {
        size_t start_idx = t * queries_per_thread;
        size_t end_idx = (t == config_.num_threads - 1) ? queries.size() : (t + 1) * queries_per_thread;
        
        futures.push_back(std::async(std::launch::async, [&, start_idx, end_idx]() {
            std::vector<double> local_lats;
            local_lats.reserve(end_idx - start_idx);
            
            for (size_t i = start_idx; i < end_idx; ++i) {
                const auto& q = queries[i];
                
                Timer timer;
                engine->range_query(q.topic, q.start_ts, q.end_ts);
                local_lats.push_back(timer.elapsed_us());
            }
            
            return local_lats;
        }));
    }
    
    for (auto& f : futures) {
        auto local = f.get();
        latencies.insert(latencies.end(), local.begin(), local.end());
    }
}

}  // namespace rtlex_bench
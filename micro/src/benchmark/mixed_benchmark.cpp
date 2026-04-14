#include "benchmark/mixed_benchmark.hpp"
#include "engine/engine_factory.hpp"
#include "common/timer.hpp"
#include <thread>
#include <future>
#include <random>
#include <algorithm>
#include <numeric>
#include <iostream>

namespace rtlex_bench {

MixedBenchmark::MixedBenchmark(const Config& config, ConvertedDataReader* reader)
    : config_(config), reader_(reader) {
    mem_monitor_ = std::make_unique<MemoryMonitor>();
    cpu_monitor_ = std::make_unique<CpuMonitor>();
}

BenchmarkResult MixedBenchmark::run() {
    BenchmarkResult result;
    result.engine = config_.engine_name;
    result.operation = "Mixed-W1-R" + std::to_string(config_.read_threads);
    
    // 根据 pattern 设置 workload_type
    switch (config_.pattern) {
        case AccessPattern::LOOP_CLOSURE:
            result.workload_type = "LoopClosure";
            break;
        case AccessPattern::RANDOM_RANGE:
            result.workload_type = "RandomRange";
            break;
        case AccessPattern::RECENT_WINDOW:
        default:
            result.workload_type = "RecentWindow";
            break;
    }
    
    mem_monitor_->set_baseline();
    mem_monitor_->start();
    cpu_monitor_->start();
    
    // 初始化引擎
    bool use_multi = EngineFactory::is_multi_topic_engine(config_.engine_name);
    
    if (use_multi) {
        multi_engine_ = std::make_unique<MultiTopicEngine>(config_.output_path, config_.topic_infos);
        for (const auto& [name, info] : config_.topic_infos) {
            multi_engine_->register_topic(info);
        }
    } else {
        auto engine = EngineFactory::create(config_.engine_name);
        engine->init(config_.output_path, EngineMode::ReadWrite);
        unified_engine_ = std::make_unique<UnifiedTopicEngine>(std::move(engine));
    }
    
    // 启动读线程
    std::vector<std::future<std::vector<double>>> reader_futures;
    
    for (int i = 0; i < config_.read_threads; ++i) {
        reader_futures.push_back(std::async(std::launch::async, [this, i]() {
            std::vector<double> latencies;
            reader_thread_func(i, latencies);
            return latencies;
        }));
    }
    
    // 写线程（主线程执行）
    Timer write_timer;
    size_t total_bytes = 0;
    size_t total_msgs = 0;
    
    reader_->iterate([&](const Message& msg) {
        // 更新时间范围
        uint64_t ts = msg.timestamp;
        uint64_t cur_min = min_ts_.load(std::memory_order_relaxed);
        if (ts < cur_min) {
            min_ts_.compare_exchange_weak(cur_min, ts, std::memory_order_relaxed);
        }
        
        // 写入
        if (use_multi) {
            multi_engine_->write_sync(msg);
        } else {
            unified_engine_->write(msg);
        }
        
        // 更新最大时间戳
        max_written_ts_.store(ts, std::memory_order_release);
        
        total_bytes += msg.data.size();
        total_msgs++;
        
        // 偶尔 yield 让读线程有机会执行
        if (total_msgs % 100 == 0) {
            std::this_thread::yield();
        }
        
        return true;
    });
    
    writer_done_ = true;
    double write_time = write_timer.elapsed_sec();
    
    // 等待读线程完成
    std::vector<double> all_latencies;
    for (auto& f : reader_futures) {
        auto lats = f.get();
        all_latencies.insert(all_latencies.end(), lats.begin(), lats.end());
    }
    
    cpu_monitor_->stop();
    mem_monitor_->stop();
    
    // 获取存储统计
    StorageBreakdown breakdown;
    if (use_multi) {
        breakdown = multi_engine_->get_storage_breakdown();
        multi_engine_->close();
    } else {
        breakdown = unified_engine_->get_storage_breakdown();
        unified_engine_->close();
    }
    
    // 填充结果
    result.duration_sec = write_time;
    result.total_messages = total_msgs;
    result.throughput_mb_s = (total_bytes / 1024.0 / 1024.0) / write_time;
    result.iops = total_msgs / write_time;
    
    if (!all_latencies.empty()) {
        std::sort(all_latencies.begin(), all_latencies.end());
        result.latency_avg_us = std::accumulate(all_latencies.begin(), all_latencies.end(), 0.0) 
                                / all_latencies.size();
        result.latency_p50_us = all_latencies[all_latencies.size() * 50 / 100];
        result.latency_p99_us = all_latencies[all_latencies.size() * 99 / 100];
        result.latency_max_us = all_latencies.back();
    }
    
    result.peak_memory_mb = mem_monitor_->get_delta_rss_mb();
    result.avg_cpu_percent = cpu_monitor_->get_avg_cpu_percent();
    result.peak_cpu_percent = cpu_monitor_->get_peak_cpu_percent();
    result.storage_total_mb = breakdown.total_bytes / 1024.0 / 1024.0;
    result.storage_data_mb = breakdown.data_bytes / 1024.0 / 1024.0;
    result.storage_index_mb = breakdown.index_bytes / 1024.0 / 1024.0;
    result.space_amplification = (total_bytes > 0) ? 
        (double)breakdown.total_bytes / total_bytes : 0.0;
    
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

void MixedBenchmark::reader_thread_func(int thread_id, std::vector<double>& latencies) {
    std::mt19937 rng(thread_id + 42);
    latencies.reserve(10000);
    
    // 收集所有 topic 名称
    std::vector<std::string> topics;
    for (const auto& [name, info] : config_.topic_infos) {
        topics.push_back(name);
    }
    
    bool use_multi = EngineFactory::is_multi_topic_engine(config_.engine_name);
    
    while (!writer_done_.load(std::memory_order_acquire)) {
        uint64_t max_ts = max_written_ts_.load(std::memory_order_acquire);
        uint64_t min_ts = min_ts_.load(std::memory_order_relaxed);
        
        // 等待足够数据
        if (max_ts <= min_ts + config_.query_range_ns * 2) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        
        // 选择 topic
        const std::string& topic = topics[rng() % topics.size()];
        
        // 生成查询（最近窗口模式）
        uint64_t query_end = max_ts - config_.query_range_ns;  // 留一些余量
        uint64_t query_start = query_end - config_.query_range_ns;
        
        if (query_start < min_ts) {
            query_start = min_ts;
        }
        
        Timer timer;
        if (use_multi) {
            multi_engine_->range_query(topic, query_start, query_end);
        } else {
            unified_engine_->range_query(topic, query_start, query_end);
        }
        latencies.push_back(timer.elapsed_us());
        
        // 限制查询速率
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

}  // namespace rtlex_bench
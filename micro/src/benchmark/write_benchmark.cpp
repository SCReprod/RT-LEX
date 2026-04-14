#include "benchmark/write_benchmark.hpp"
#include "engine/engine_factory.hpp"
#include "common/timer.hpp"
#include <iostream>
#include <iomanip>

namespace rtlex_bench {

WriteBenchmark::WriteBenchmark(const Config& config, ConvertedDataReader* reader)
    : config_(config), reader_(reader) {
    mem_monitor_ = std::make_unique<MemoryMonitor>();
    cpu_monitor_ = std::make_unique<CpuMonitor>();
}

BenchmarkResult WriteBenchmark::run() {
    BenchmarkResult result;
    result.engine = config_.engine_name;
    result.operation = "WriteOnly";
    result.workload_type = "Sequential";
    
    // 统计 topic 信息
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
    
    // 设置内存基线
    mem_monitor_->set_baseline();
    mem_monitor_->start();
    cpu_monitor_->start();
    
    size_t total_bytes = 0;
    size_t total_msgs = 0;
    
    Timer timer;
    
    if (config_.use_multi_topic) {
        // RT-LEX: 使用多 topic 引擎
        MultiTopicEngine engine(config_.output_path, config_.topic_infos);
        
        // 注册所有 topic
        for (const auto& [name, info] : config_.topic_infos) {
            engine.register_topic(info);
        }
        
        // 流式写入
        reader_->iterate([&](const Message& msg) {
            engine.write_async(msg);
            total_bytes += msg.data.size();
            total_msgs++;
            
            if (total_msgs % 10000 == 0) {
                std::cout << "\r  Written: " << total_msgs << " messages, "
                          << std::fixed << std::setprecision(2) 
                          << (total_bytes / 1024.0 / 1024.0) << " MB" << std::flush;
            }
            return true;
        });
        
        engine.wait_all_writes();
        result.storage_total_mb = engine.get_storage_breakdown().total_bytes / 1024.0 / 1024.0;
        result.storage_data_mb = engine.get_storage_breakdown().data_bytes / 1024.0 / 1024.0;
        result.storage_index_mb = engine.get_storage_breakdown().index_bytes / 1024.0 / 1024.0;
        
    } else {
        // 其他引擎: 统一存储
        auto engine = EngineFactory::create(config_.engine_name);
        engine->init(config_.output_path, EngineMode::Write);
        
        reader_->iterate([&](const Message& msg) {
            engine->write(msg);
            total_bytes += msg.data.size();
            total_msgs++;
            
            if (total_msgs % 10000 == 0) {
                std::cout << "\r  Written: " << total_msgs << " messages, "
                          << std::fixed << std::setprecision(2)
                          << (total_bytes / 1024.0 / 1024.0) << " MB" << std::flush;
            }
            return true;
        });
        
        engine->flush();
        auto breakdown = engine->get_storage_breakdown();
        result.storage_total_mb = breakdown.total_bytes / 1024.0 / 1024.0;
        result.storage_data_mb = breakdown.data_bytes / 1024.0 / 1024.0;
        result.storage_index_mb = breakdown.index_bytes / 1024.0 / 1024.0;
        engine->close();
    }
    
    std::cout << "\n";
    
    double elapsed = timer.elapsed_sec();
    
    cpu_monitor_->stop();
    mem_monitor_->stop();
    
    // 填充结果
    result.duration_sec = elapsed;
    result.total_messages = total_msgs;
    result.throughput_mb_s = (total_bytes / 1024.0 / 1024.0) / elapsed;
    result.iops = total_msgs / elapsed;
    result.peak_memory_mb = mem_monitor_->get_delta_rss_mb();
    result.avg_cpu_percent = cpu_monitor_->get_avg_cpu_percent();
    result.peak_cpu_percent = cpu_monitor_->get_peak_cpu_percent();
    result.space_amplification = (total_bytes > 0) ? 
        (result.storage_total_mb * 1024 * 1024) / total_bytes : 0.0;
    
    return result;
}

}  // namespace rtlex_bench
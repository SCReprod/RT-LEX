#pragma once

#include <atomic>
#include <thread>
#include <chrono>

namespace rtlex_bench {

class MemoryMonitor {
public:
    MemoryMonitor();
    ~MemoryMonitor();
    
    void start();
    void stop();
    
    double get_peak_rss_mb() const;
    double get_current_rss_mb() const;
    double get_baseline_rss_mb() const;
    double get_delta_rss_mb() const;  // peak - baseline
    
    // 设置基线（在加载数据后调用）
    void set_baseline();
    
private:
    static double read_rss_mb();
    
    std::atomic<bool> running_{false};
    std::thread monitor_thread_;
    std::atomic<double> peak_rss_mb_{0.0};
    std::atomic<double> baseline_rss_mb_{0.0};
    int sample_interval_ms_ = 10;
};

}  // namespace rtlex_bench
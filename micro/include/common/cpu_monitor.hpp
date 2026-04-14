#pragma once

#include <atomic>
#include <thread>
#include <vector>

namespace rtlex_bench {

class CpuMonitor {
public:
    CpuMonitor();
    ~CpuMonitor();
    
    void start();
    void stop();
    
    double get_avg_cpu_percent() const;
    double get_peak_cpu_percent() const;
    
private:
    struct CpuTimes {
        uint64_t user;
        uint64_t nice;
        uint64_t system;
        uint64_t idle;
        uint64_t iowait;
    };
    
    static CpuTimes read_cpu_times();
    static double calc_cpu_percent(const CpuTimes& prev, const CpuTimes& curr);
    
    std::atomic<bool> running_{false};
    std::thread monitor_thread_;
    std::vector<double> samples_;
    std::atomic<double> peak_cpu_percent_{0.0};
    int sample_interval_ms_ = 50;
};

}  // namespace rtlex_bench
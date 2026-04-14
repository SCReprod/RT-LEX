#include "common/memory_monitor.hpp"
#include <fstream>
#include <unistd.h>

namespace rtlex_bench {

MemoryMonitor::MemoryMonitor() = default;

MemoryMonitor::~MemoryMonitor() {
    stop();
}

double MemoryMonitor::read_rss_mb() {
    std::ifstream statm("/proc/self/statm");
    if (!statm) return 0.0;
    
    long size, resident;
    statm >> size >> resident;
    
    long page_size = sysconf(_SC_PAGESIZE);
    return (resident * page_size) / (1024.0 * 1024.0);
}

void MemoryMonitor::start() {
    if (running_) return;
    
    running_ = true;
    double curr = read_rss_mb();
    peak_rss_mb_ = curr;
    
    monitor_thread_ = std::thread([this]() {
        while (running_) {
            double curr = read_rss_mb();
            double peak = peak_rss_mb_.load(std::memory_order_relaxed);
            if (curr > peak) {
                peak_rss_mb_.store(curr, std::memory_order_relaxed);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(sample_interval_ms_));
        }
    });
}

void MemoryMonitor::stop() {
    if (!running_) return;
    
    running_ = false;
    if (monitor_thread_.joinable()) {
        monitor_thread_.join();
    }
}

void MemoryMonitor::set_baseline() {
    baseline_rss_mb_ = read_rss_mb();
}

double MemoryMonitor::get_peak_rss_mb() const {
    return peak_rss_mb_.load(std::memory_order_relaxed);
}

double MemoryMonitor::get_current_rss_mb() const {
    return read_rss_mb();
}

double MemoryMonitor::get_baseline_rss_mb() const {
    return baseline_rss_mb_.load(std::memory_order_relaxed);
}

double MemoryMonitor::get_delta_rss_mb() const {
    double peak = peak_rss_mb_.load(std::memory_order_relaxed);
    double baseline = baseline_rss_mb_.load(std::memory_order_relaxed);
    return peak - baseline;
}

}  // namespace rtlex_bench
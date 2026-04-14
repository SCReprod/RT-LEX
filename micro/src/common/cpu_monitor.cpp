#include "common/cpu_monitor.hpp"
#include <fstream>
#include <sstream>
#include <numeric>

namespace rtlex_bench {

CpuMonitor::CpuMonitor() = default;

CpuMonitor::~CpuMonitor() {
    stop();
}

CpuMonitor::CpuTimes CpuMonitor::read_cpu_times() {
    CpuTimes times{};
    std::ifstream stat("/proc/stat");
    if (!stat) return times;
    
    std::string line;
    std::getline(stat, line);
    
    std::istringstream iss(line);
    std::string cpu;
    iss >> cpu >> times.user >> times.nice >> times.system 
        >> times.idle >> times.iowait;
    
    return times;
}

double CpuMonitor::calc_cpu_percent(const CpuTimes& prev, const CpuTimes& curr) {
    uint64_t prev_idle = prev.idle + prev.iowait;
    uint64_t curr_idle = curr.idle + curr.iowait;
    
    uint64_t prev_total = prev.user + prev.nice + prev.system + prev_idle;
    uint64_t curr_total = curr.user + curr.nice + curr.system + curr_idle;
    
    uint64_t total_diff = curr_total - prev_total;
    uint64_t idle_diff = curr_idle - prev_idle;
    
    if (total_diff == 0) return 0.0;
    
    return 100.0 * (total_diff - idle_diff) / total_diff;
}

void CpuMonitor::start() {
    if (running_) return;
    
    running_ = true;
    samples_.clear();
    peak_cpu_percent_ = 0.0;
    
    monitor_thread_ = std::thread([this]() {
        CpuTimes prev = read_cpu_times();
        std::this_thread::sleep_for(std::chrono::milliseconds(sample_interval_ms_));
        
        while (running_) {
            CpuTimes curr = read_cpu_times();
            double percent = calc_cpu_percent(prev, curr);
            
            samples_.push_back(percent);
            
            double peak = peak_cpu_percent_.load(std::memory_order_relaxed);
            if (percent > peak) {
                peak_cpu_percent_.store(percent, std::memory_order_relaxed);
            }
            
            prev = curr;
            std::this_thread::sleep_for(std::chrono::milliseconds(sample_interval_ms_));
        }
    });
}

void CpuMonitor::stop() {
    if (!running_) return;
    
    running_ = false;
    if (monitor_thread_.joinable()) {
        monitor_thread_.join();
    }
}

double CpuMonitor::get_avg_cpu_percent() const {
    if (samples_.empty()) return 0.0;
    double sum = std::accumulate(samples_.begin(), samples_.end(), 0.0);
    return sum / samples_.size();
}

double CpuMonitor::get_peak_cpu_percent() const {
    return peak_cpu_percent_.load(std::memory_order_relaxed);
}

}  // namespace rtlex_bench
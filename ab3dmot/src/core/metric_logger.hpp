#pragma once
// ---------------------------------------------------------------------------
// MetricLogger — thread-safe metric collector for the AB3DMOT benchmark.
// ---------------------------------------------------------------------------

#include "core/types.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <numeric>
#include <string>
#include <vector>

#ifdef __linux__
#include <unistd.h>
#include <fstream>
#endif

namespace ab3dmot_bench {

class MetricLogger {
public:
    explicit MetricLogger(const std::string& output_dir) : output_dir_(output_dir) {
        sample_memory();
    }

    void log_write_latency(double us) {
        std::lock_guard<std::mutex> lk(mu_);
        write_lats_.push_back(us);
    }

    void log_read_latency(double us, size_t result_count = 0) {
        std::lock_guard<std::mutex> lk(mu_);
        read_lats_.push_back(us);
        (void)result_count;
    }

    void sample_memory() {
        double rss = get_current_rss_mb();
        std::lock_guard<std::mutex> lk(mu_);
        if (rss > peak_rss_mb_) peak_rss_mb_ = rss;
    }

    void sample_engine_memory(double mb) {
        std::lock_guard<std::mutex> lk(mu_);
        if (mb > peak_engine_ram_mb_) peak_engine_ram_mb_ = mb;
    }

    BenchmarkMetrics aggregate() const {
        std::lock_guard<std::mutex> lk(mu_);
        BenchmarkMetrics m;
        m.peak_ram_mb    = peak_rss_mb_;
        m.engine_ram_mb  = peak_engine_ram_mb_;
        m.total_write_ops = write_lats_.size();
        m.total_read_ops  = read_lats_.size();

        if (!write_lats_.empty()) {
            std::vector<double> wl(write_lats_);
            double sum = std::accumulate(wl.begin(), wl.end(), 0.0);
            m.avg_write_latency_us = sum / static_cast<double>(wl.size());
            std::sort(wl.begin(), wl.end());
            size_t p99 = static_cast<size_t>(std::ceil(0.99 * wl.size())) - 1;
            m.p99_write_latency_us = wl[p99];
        }

        if (!read_lats_.empty()) {
            std::vector<double> rl(read_lats_);
            double sum = std::accumulate(rl.begin(), rl.end(), 0.0);
            m.avg_read_latency_us = sum / static_cast<double>(rl.size());
            std::sort(rl.begin(), rl.end());
            size_t p99 = static_cast<size_t>(std::ceil(0.99 * rl.size())) - 1;
            m.p99_read_latency_us = rl[p99];
        }

        return m;
    }

    /// Write one-row summary CSV (append mode).
    void export_summary_csv(const std::string& path,
                            const BenchmarkMetrics& m,
                            const std::string& engine,
                            const std::string& sequence,
                            int read_threads) const {
        bool exists = std::ifstream(path).good();
        std::ofstream f(path, std::ios::app);
        if (!exists) {
            f << "Engine,Sequence,Threads,Exec_Mode,"
                 "End2End_Time_s,Writes_per_sec,Reads_per_sec,"
                 "Avg_Read_Lat_us,P99_Read_Lat_us,"
                 "Avg_Write_Lat_us,P99_Write_Lat_us,"
                 "Peak_RAM_MB,Engine_RAM_MB,Avg_CPU_pct,"
                 "Total_Frames,Total_Tracks,Status\n";
        }
        f << engine << "," << sequence << "," << read_threads << ","
          << m.exec_mode << ","
          << std::fixed
          << std::setprecision(3) << m.end_to_end_sec << ","
          << std::setprecision(1) << m.writes_per_sec << ","
          << std::setprecision(1) << m.reads_per_sec << ","
          << std::setprecision(3) << m.avg_read_latency_us << ","
          << std::setprecision(3) << m.p99_read_latency_us << ","
          << std::setprecision(3) << m.avg_write_latency_us << ","
          << std::setprecision(3) << m.p99_write_latency_us << ","
          << std::setprecision(2) << m.peak_ram_mb << ","
          << std::setprecision(2) << m.engine_ram_mb << ","
          << std::setprecision(1) << m.avg_cpu_pct << ","
          << m.total_frames << ","
          << m.total_tracks << ","
          << m.status << "\n";
    }

private:
    static double get_current_rss_mb() {
#ifdef __linux__
        FILE* fp = std::fopen("/proc/self/statm", "r");
        if (!fp) return 0.0;
        long pages = 0;
        if (std::fscanf(fp, "%*d %ld", &pages) != 1) pages = 0;
        std::fclose(fp);
        long page_size = sysconf(_SC_PAGESIZE);
        return static_cast<double>(pages * page_size) / (1024.0 * 1024.0);
#else
        return 0.0;
#endif
    }

    mutable std::mutex mu_;
    std::vector<double> write_lats_;
    std::vector<double> read_lats_;
    double peak_rss_mb_        = 0.0;
    double peak_engine_ram_mb_ = 0.0;
    std::string output_dir_;
};

}  // namespace ab3dmot_bench

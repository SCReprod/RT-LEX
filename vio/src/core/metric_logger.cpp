#include "metric_logger.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <sstream>
#include <cstdio>

// Linux-specific: read RSS from /proc/self/statm
#ifdef __linux__
#include <unistd.h>
#endif

namespace algo_bench {

// ---------------------------------------------------------------------------
// Construction / Destruction
// ---------------------------------------------------------------------------
MetricLogger::MetricLogger(const std::string& output_dir)
    : output_dir_(output_dir) {
    sample_memory();  // initial reading
}

MetricLogger::~MetricLogger() = default;

// ---------------------------------------------------------------------------
// Low-level recording
// ---------------------------------------------------------------------------
void MetricLogger::log_latency(const std::string& context,
                               double latency_us,
                               size_t result_count) {
    std::lock_guard<std::mutex> lk(mu_);
    LatencySample s;
    s.query_start_ns = 0;
    s.query_end_ns   = 0;
    s.latency_us     = latency_us;
    s.result_count   = result_count;
    s.context        = context;
    samples_.push_back(std::move(s));
    read_latencies_us_.push_back(latency_us);
}

void MetricLogger::log_frame(uint64_t /*timestamp_ns*/, bool dropped) {
    std::lock_guard<std::mutex> lk(mu_);
    ++total_frames_;
    if (dropped) ++dropped_frames_;
}

void MetricLogger::log_write_latency(double latency_us) {
    std::lock_guard<std::mutex> lk(mu_);
    write_latencies_us_.push_back(latency_us);
}

void MetricLogger::log_read_latency(double latency_us) {
    std::lock_guard<std::mutex> lk(mu_);
    read_latencies_us_.push_back(latency_us);
}

void MetricLogger::sample_memory() {
    double rss = get_current_rss_mb();
    std::lock_guard<std::mutex> lk(mu_);
    if (rss > peak_rss_mb_) peak_rss_mb_ = rss;
}

void MetricLogger::sample_engine_memory(double mb) {
    std::lock_guard<std::mutex> lk(mu_);
    if (mb > peak_engine_ram_mb_) peak_engine_ram_mb_ = mb;
}

// ---------------------------------------------------------------------------
// ScopedTimer
// ---------------------------------------------------------------------------
MetricLogger::ScopedTimer::ScopedTimer(MetricLogger& logger,
                                       const std::string& context,
                                       size_t result_count_hint)
    : logger_(logger),
      context_(context),
      result_count_(result_count_hint),
      start_(std::chrono::steady_clock::now()) {}

MetricLogger::ScopedTimer::~ScopedTimer() {
    auto end = std::chrono::steady_clock::now();
    double us = std::chrono::duration<double, std::micro>(end - start_).count();
    logger_.log_latency(context_, us, result_count_);
}

void MetricLogger::ScopedTimer::set_result_count(size_t n) {
    result_count_ = n;
}

// ---------------------------------------------------------------------------
// Aggregation
// ---------------------------------------------------------------------------
AlgorithmMetrics MetricLogger::aggregate() const {
    std::lock_guard<std::mutex> lk(mu_);

    AlgorithmMetrics m;
    m.total_frames    = total_frames_;
    m.dropped_frames  = dropped_frames_;
    m.peak_ram_mb     = peak_rss_mb_;
    m.engine_ram_mb   = peak_engine_ram_mb_;
    m.total_queries   = samples_.size();
    m.latency_samples = samples_;

    if (!samples_.empty()) {
        std::vector<double> lats;
        lats.reserve(samples_.size());
        for (auto& s : samples_) lats.push_back(s.latency_us);

        double sum = std::accumulate(lats.begin(), lats.end(), 0.0);
        m.avg_query_latency_us = sum / static_cast<double>(lats.size());
        m.max_query_latency_us = *std::max_element(lats.begin(), lats.end());

        std::sort(lats.begin(), lats.end());
        size_t p99_idx = static_cast<size_t>(std::ceil(0.99 * lats.size())) - 1;
        m.p99_query_latency_us = lats[p99_idx];
    }

    // Read latency stats
    if (!read_latencies_us_.empty()) {
        std::vector<double> rlats(read_latencies_us_);
        double sum = std::accumulate(rlats.begin(), rlats.end(), 0.0);
        m.avg_read_latency_us = sum / static_cast<double>(rlats.size());

        std::sort(rlats.begin(), rlats.end());
        size_t p99_idx = static_cast<size_t>(std::ceil(0.99 * rlats.size())) - 1;
        m.p99_read_latency_us = rlats[p99_idx];
    }

    // Write latency P99
    if (!write_latencies_us_.empty()) {
        std::vector<double> wlats(write_latencies_us_);
        std::sort(wlats.begin(), wlats.end());
        size_t p99_idx = static_cast<size_t>(std::ceil(0.99 * wlats.size())) - 1;
        m.p99_write_latency_us = wlats[p99_idx];
    }

    return m;
}

// ---------------------------------------------------------------------------
// CSV export
// ---------------------------------------------------------------------------
void MetricLogger::export_latency_csv(const std::string& path) const {
    std::lock_guard<std::mutex> lk(mu_);
    std::ofstream f(path);
    f << "context,latency_us,result_count\n";
    for (auto& s : samples_) {
        f << s.context << ","
          << std::fixed << std::setprecision(3) << s.latency_us << ","
          << s.result_count << "\n";
    }
}

void MetricLogger::export_summary_csv(const std::string& path,
                                      const AlgorithmMetrics& m,
                                      const std::string& engine,
                                      const std::string& dataset) const {
    // Append if file already exists (so multiple runs accumulate)
    bool exists = std::ifstream(path).good();
    std::ofstream f(path, std::ios::app);
    if (!exists) {
        f << "engine,dataset,exec_mode,peak_ram_mb,engine_ram_mb,"
             "avg_query_lat_us,p99_query_lat_us,avg_read_lat_us,p99_read_lat_us,"
             "max_query_lat_us,total_queries,total_frames,dropped_frames,"
             "ate_rmse,p99_write_lat_us,status\n";
    }
    f << engine << "," << dataset << ","
      << m.exec_mode << ","
      << std::fixed << std::setprecision(2) << m.peak_ram_mb << ","
      << m.engine_ram_mb << ","
      << std::setprecision(3) << m.avg_query_latency_us << ","
      << m.p99_query_latency_us << ","
      << m.avg_read_latency_us << ","
      << m.p99_read_latency_us << ","
      << m.max_query_latency_us << ","
      << m.total_queries << ","
      << m.total_frames << ","
      << m.dropped_frames << ","
      << std::setprecision(6) << m.ate_rmse << ","
      << std::setprecision(3) << m.p99_write_latency_us << ","
      << m.status << "\n";
}

// ---------------------------------------------------------------------------
// Helper: read current RSS in MB
// ---------------------------------------------------------------------------
double MetricLogger::get_current_rss_mb() {
#ifdef __linux__
    FILE* fp = std::fopen("/proc/self/statm", "r");
    if (!fp) return 0.0;
    long pages = 0;
    // statm: size resident shared text lib data dt
    if (std::fscanf(fp, "%*ld %ld", &pages) != 1) pages = 0;
    std::fclose(fp);
    long page_size = sysconf(_SC_PAGESIZE);
    return static_cast<double>(pages * page_size) / (1024.0 * 1024.0);
#else
    return 0.0;
#endif
}

}  // namespace algo_bench

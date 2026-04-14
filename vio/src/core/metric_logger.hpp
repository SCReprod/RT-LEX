#pragma once
// ---------------------------------------------------------------------------
// MetricLogger — thread-safe, unified metric collector.
//
// Records both system metrics (peak RAM, query latency) and application
// metrics (ATE, frame drops) so that *every* algorithm runner produces
// identically-formatted CSV output.
// ---------------------------------------------------------------------------

#include "types.hpp"
#include <chrono>
#include <mutex>
#include <string>
#include <vector>
#include <fstream>

namespace algo_bench {

class MetricLogger {
public:
    explicit MetricLogger(const std::string& output_dir);
    ~MetricLogger();

    // --- low-level recording ------------------------------------------------

    /// Record a single latency sample (thread-safe).
    void log_latency(const std::string& context,
                     double latency_us,
                     size_t result_count);

    /// Record a write latency sample (thread-safe).
    void log_write_latency(double latency_us);

    /// Record a read latency sample (thread-safe).
    void log_read_latency(double latency_us);

    /// Record a frame processed by the algorithm.
    void log_frame(uint64_t timestamp_ns, bool dropped);

    /// Sample current process RSS and update peak (call periodically).
    void sample_memory();

    /// Track engine-specific memory usage in MB (call periodically).
    void sample_engine_memory(double mb);

    // --- high-level helpers --------------------------------------------------

    /// RAII timer — logs a latency sample when destroyed.
    class ScopedTimer {
    public:
        ScopedTimer(MetricLogger& logger,
                    const std::string& context,
                    size_t result_count_hint = 0);
        ~ScopedTimer();
        void set_result_count(size_t n);
    private:
        MetricLogger& logger_;
        std::string context_;
        size_t result_count_;
        std::chrono::steady_clock::time_point start_;
    };

    // --- export -------------------------------------------------------------

    /// Fill an AlgorithmMetrics struct with the aggregated numbers.
    AlgorithmMetrics aggregate() const;

    /// Write per-query latency CSV: timestamp_ns,context,latency_us,results
    void export_latency_csv(const std::string& path) const;

    /// Write summary CSV (one row per algorithm run).
    void export_summary_csv(const std::string& path,
                            const AlgorithmMetrics& m,
                            const std::string& engine,
                            const std::string& dataset) const;

private:
    static double get_current_rss_mb();

    mutable std::mutex mu_;
    std::vector<LatencySample> samples_;
    std::vector<double> write_latencies_us_;
    std::vector<double> read_latencies_us_;
    size_t total_frames_  = 0;
    size_t dropped_frames_ = 0;
    double peak_rss_mb_   = 0.0;
    double peak_engine_ram_mb_ = 0.0;
    std::string output_dir_;
};

}  // namespace algo_bench

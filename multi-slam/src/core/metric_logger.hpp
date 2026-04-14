#pragma once
// ---------------------------------------------------------------------------
// MetricLogger — thread-safe metric collector for multi-robot SLAM bench.
//
// Extends the single-agent logger with:
//   - Per-merge-event sync-latency recording
//   - Normal-vs-Merge throughput tracking
//   - Merged map export path bookkeeping
// ---------------------------------------------------------------------------

#include "types.hpp"
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace multi_slam {

class StorageBackend;  // forward declaration

class MetricLogger {
public:
    explicit MetricLogger(const std::string& output_dir);
    ~MetricLogger();

    // --- latency recording (thread-safe) ------------------------------------
    void log_latency(const std::string& context,
                     double latency_us,
                     size_t result_count);

    /// Record a write latency sample (thread-safe).
    void log_write_latency(double latency_us);

    /// Record a read latency sample (thread-safe).
    void log_read_latency(double latency_us);

    /// Record per-robot memory estimate (thread-safe).
    void log_robot_ram(const std::string& robot, double ram_mb);

    // --- frame / throughput tracking ----------------------------------------
    void log_frame(uint64_t timestamp_ns, bool during_merge);
    void begin_merge();    // mark start of a merge window
    void end_merge();      // mark end of a merge window

    // --- merge event recording ----------------------------------------------
    void log_merge_event(const MergeEvent& ev);

    // --- memory sampling ----------------------------------------------------
    /// Set the storage backend pointer for application-level memory polling.
    void set_backend(StorageBackend* backend) { backend_ = backend; }

    /// Sample the backend's memory usage and update peak tracking.
    void sample_memory();

    /// Return the current backend memory usage in MB (thread-safe).
    double current_backend_mb() const;

    // --- RAII timer ---------------------------------------------------------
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

    // --- export / aggregation -----------------------------------------------
    MultiSlamMetrics aggregate() const;

    void export_latency_csv(const std::string& path) const;
    void export_merge_csv(const std::string& path) const;
    void export_summary_csv(const std::string& path,
                            const MultiSlamMetrics& m,
                            const std::string& engine,
                            const std::string& dataset) const;

private:
    mutable std::mutex mu_;
    StorageBackend* backend_ = nullptr;  // non-owning, for memory polling
    std::vector<LatencySample> samples_;
    std::vector<MergeEvent>    merge_events_;

    // Frame counters for normal vs merge throughput
    size_t normal_frames_      = 0;
    double normal_duration_s_  = 0.0;
    size_t merge_frames_       = 0;
    double merge_duration_s_   = 0.0;

    bool   in_merge_           = false;
    size_t total_merge_count_  = 0;
    double total_merge_wall_s_ = 0.0;   // total wall-time spent in merge blocks
    std::chrono::steady_clock::time_point merge_start_;
    std::chrono::steady_clock::time_point last_frame_time_;
    bool   has_last_frame_     = false;

    double peak_rss_mb_        = 0.0;   // peak backend memory (MB)
    std::string output_dir_;

    std::vector<double> write_latencies_us_;
    std::vector<double> read_latencies_us_;
    std::unordered_map<std::string, double> peak_robot_ram_mb_;
};

}  // namespace multi_slam

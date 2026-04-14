#include "metric_logger.hpp"
#include "storage_backend.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <numeric>

namespace multi_slam {

// ---------------------------------------------------------------------------
// Construction / Destruction
// ---------------------------------------------------------------------------
MetricLogger::MetricLogger(const std::string& output_dir)
    : output_dir_(output_dir) {
    sample_memory();
}

MetricLogger::~MetricLogger() = default;

// ---------------------------------------------------------------------------
// Latency recording
// ---------------------------------------------------------------------------
void MetricLogger::log_latency(const std::string& context,
                               double latency_us,
                               size_t result_count) {
    std::lock_guard<std::mutex> lk(mu_);
    LatencySample s{};
    s.latency_us   = latency_us;
    s.result_count  = result_count;
    s.context       = context;
    samples_.push_back(std::move(s));
}

void MetricLogger::log_write_latency(double latency_us) {
    std::lock_guard<std::mutex> lk(mu_);
    write_latencies_us_.push_back(latency_us);
}

void MetricLogger::log_read_latency(double latency_us) {
    std::lock_guard<std::mutex> lk(mu_);
    read_latencies_us_.push_back(latency_us);
}

void MetricLogger::log_robot_ram(const std::string& robot, double ram_mb) {
    std::lock_guard<std::mutex> lk(mu_);
    auto& peak = peak_robot_ram_mb_[robot];
    if (ram_mb > peak) peak = ram_mb;
}

// ---------------------------------------------------------------------------
// Frame / throughput tracking
// ---------------------------------------------------------------------------
void MetricLogger::log_frame(uint64_t /*timestamp_ns*/, bool during_merge) {
    std::lock_guard<std::mutex> lk(mu_);
    auto now = std::chrono::steady_clock::now();
    if (has_last_frame_) {
        double dt = std::chrono::duration<double>(now - last_frame_time_).count();
        if (during_merge || in_merge_) {
            ++merge_frames_;
            merge_duration_s_ += dt;
        } else {
            ++normal_frames_;
            normal_duration_s_ += dt;
        }
    }
    last_frame_time_ = now;
    has_last_frame_ = true;
}

void MetricLogger::begin_merge() {
    std::lock_guard<std::mutex> lk(mu_);
    in_merge_ = true;
    merge_start_ = std::chrono::steady_clock::now();
}

void MetricLogger::end_merge() {
    std::lock_guard<std::mutex> lk(mu_);
    if (in_merge_) {
        double dt = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - merge_start_).count();
        total_merge_wall_s_ += dt;
        ++total_merge_count_;
    }
    in_merge_ = false;
}

// ---------------------------------------------------------------------------
// Merge event recording
// ---------------------------------------------------------------------------
void MetricLogger::log_merge_event(const MergeEvent& ev) {
    std::lock_guard<std::mutex> lk(mu_);
    merge_events_.push_back(ev);
}

// ---------------------------------------------------------------------------
// Memory sampling  (polls StorageBackend instead of process RSS)
// ---------------------------------------------------------------------------
void MetricLogger::sample_memory() {
    if (!backend_) return;
    double mb = static_cast<double>(backend_->get_memory_usage_bytes()) / (1024.0 * 1024.0);
    std::lock_guard<std::mutex> lk(mu_);
    if (mb > peak_rss_mb_) peak_rss_mb_ = mb;
}

double MetricLogger::current_backend_mb() const {
    if (!backend_) return 0.0;
    return static_cast<double>(backend_->get_memory_usage_bytes()) / (1024.0 * 1024.0);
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
MultiSlamMetrics MetricLogger::aggregate() const {
    std::lock_guard<std::mutex> lk(mu_);

    MultiSlamMetrics m;
    m.peak_ram_mb     = peak_rss_mb_;
    m.total_queries   = samples_.size();
    m.latency_samples = samples_;
    m.merge_events    = merge_events_;
    m.total_merges    = merge_events_.size();

    // Latency statistics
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

    // Throughput
    m.normal_fps = (normal_duration_s_ > 0.0)
        ? static_cast<double>(normal_frames_) / normal_duration_s_ : 0.0;

    // Merge FPS: since merges block the main loop synchronously, no
    // LiDAR frames are actually processed during the merge window.
    // We estimate the effective merge-era throughput as:
    //   merge_fps = normal_frame_count_near_merges / (normal_dt + merge_wall_time)
    // i.e., how much the overall processing rate drops when merge I/O
    // is included in the time budget.
    if (total_merge_count_ > 0 && m.normal_fps > 0.0 && total_merge_wall_s_ > 0.0) {
        // Average merge wall-time per event
        double avg_merge_s = total_merge_wall_s_ / total_merge_count_;
        // How many normal frames would fit in one merge interval
        double normal_interval = (normal_frames_ > 0)
            ? normal_duration_s_ / normal_frames_ : 0.1;
        // Effective FPS if merge overhead is amortised into the next window
        double frames_per_window = 1.0; // one LiDAR frame period
        double effective_period = normal_interval + avg_merge_s / (normal_frames_ > 0 ? static_cast<double>(normal_frames_) / total_merge_count_ : 1.0);
        m.merge_fps = 1.0 / effective_period;
    } else {
        m.merge_fps = m.normal_fps;
    }
    m.throughput_drop_pct = (m.normal_fps > 0.0)
        ? (m.normal_fps - m.merge_fps) / m.normal_fps * 100.0 : 0.0;

    // Merge sync latency
    if (!merge_events_.empty()) {
        double sync_sum = 0.0;
        for (auto& ev : merge_events_) sync_sum += ev.sync_latency_ms;
        m.avg_sync_latency_ms = sync_sum / static_cast<double>(merge_events_.size());
    }

    m.total_frames = normal_frames_ + merge_frames_;

    // Write latency P99 + Max
    if (!write_latencies_us_.empty()) {
        std::vector<double> wlats(write_latencies_us_);
        std::sort(wlats.begin(), wlats.end());
        size_t p99_idx = static_cast<size_t>(std::ceil(0.99 * wlats.size())) - 1;
        m.p99_write_latency_us = wlats[p99_idx];
        m.max_write_latency_us = wlats.back();
    }

    // Per-robot peak RAM
    m.per_robot_ram_mb = peak_robot_ram_mb_;

    // Read latency P99 + Avg
    if (!read_latencies_us_.empty()) {
        std::vector<double> rlats(read_latencies_us_);
        double sum = std::accumulate(rlats.begin(), rlats.end(), 0.0);
        m.avg_read_latency_us = sum / static_cast<double>(rlats.size());
        std::sort(rlats.begin(), rlats.end());
        size_t p99_idx = static_cast<size_t>(std::ceil(0.99 * rlats.size())) - 1;
        m.p99_read_latency_us = rlats[p99_idx];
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

void MetricLogger::export_merge_csv(const std::string& path) const {
    std::lock_guard<std::mutex> lk(mu_);
    std::ofstream f(path);
    f << "trigger_ts_ns,robot_a,robot_b,sync_latency_ms,messages_read,icp_latency_ms\n";
    for (auto& ev : merge_events_) {
        f << ev.trigger_ts_ns << ","
          << ev.robot_a << "," << ev.robot_b << ","
          << std::fixed << std::setprecision(3) << ev.sync_latency_ms << ","
          << ev.messages_read << ","
          << ev.icp_latency_ms << "\n";
    }
}

void MetricLogger::export_summary_csv(const std::string& path,
                                      const MultiSlamMetrics& m,
                                      const std::string& engine,
                                      const std::string& dataset) const {
    bool exists = std::ifstream(path).good();
    std::ofstream f(path, std::ios::app);
    if (!exists) {
        f << "Dataset,Mode,Exec_Mode,End2End_Time_s,"
             "Sync_Latency_ms,Normal_FPS,Merge_FPS,T_Drop_%,"
             "Total_Peak_RAM_MB,Alpha_RAM_MB,Bob_RAM_MB,Carol_RAM_MB,"
             "P99_Write_Lat_us,Max_Write_Lat_us,Total_Merges,Failed_Merges,Total_Queries,"
             "Avg_Read_Lat_us,P99_Read_Lat_us,Status\n";
    }
    auto get_robot_ram = [&](const std::string& robot) {
        auto it = m.per_robot_ram_mb.find(robot);
        return (it == m.per_robot_ram_mb.end()) ? 0.0 : it->second;
    };
    f << dataset << "," << engine << ","
      << m.exec_mode << ","
      << std::fixed << std::setprecision(3) << m.end_to_end_sec << ","
      << m.avg_sync_latency_ms << ","
      << std::setprecision(1) << m.normal_fps << ","
      << m.merge_fps << ","
      << m.throughput_drop_pct << ","
      << std::setprecision(2) << m.peak_ram_mb << ","
      << get_robot_ram("Alpha") << ","
      << get_robot_ram("Bob") << ","
      << get_robot_ram("Carol") << ","
      << std::setprecision(3) << m.p99_write_latency_us;
    f << "," << std::setprecision(3) << m.max_write_latency_us;
    auto fm_it = m.extras.find("failed_merges");
    size_t failed_merges = (fm_it != m.extras.end()) ? std::stoull(fm_it->second) : 0;
    f << "," << m.total_merges << "," << failed_merges << "," << m.total_queries
      << "," << std::setprecision(3) << m.avg_read_latency_us
      << "," << std::setprecision(3) << m.p99_read_latency_us
      << "," << m.status << "\n";
}

}  // namespace multi_slam

#pragma once
// ---------------------------------------------------------------------------
// KimeraMultiRunner — Multi-robot SLAM runner that emulates the I/O pattern
// of Kimera-Multi's distributed map merging.
//
// Architecture:
//   - N robots (from S3E: Alpha, Bob, Carol) run independent frontends.
//   - Each robot continuously writes sensor data to the StorageBackend.
//   - Periodically, a "Map Merge" event is triggered between a pair of
//     robots. This causes a heavy burst read of historical LiDAR scans
//     from the storage engine, followed by ICP alignment.
//   - Metrics capture the storage I/O latency during the merge burst
//     vs. the normal write-only throughput.
//
// NOTE: Kimera-Multi is a full ROS/catkin system (GTSAM, DBoW2, DPGO, etc.)
// and the S3E dataset provides LiDAR+IMU (no stereo cameras needed by
// Kimera-VIO). This runner simulates the *storage access pattern* of
// Kimera-Multi's map merging without requiring the ROS dependency chain.
// ---------------------------------------------------------------------------

#include "core/types.hpp"
#include "core/storage_backend.hpp"
#include "core/metric_logger.hpp"

#include <Eigen/Core>
#include <Eigen/Geometry>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace multi_slam {

// ---------------------------------------------------------------------------
// Minimal CDR PointCloud2 parser (extracts XYZ float32 fields only).
// S3E uses ROS2 CDR encoding: 4-byte encapsulation header + data.
// ---------------------------------------------------------------------------
struct PointXYZ { float x, y, z; };

inline std::vector<PointXYZ> parse_pointcloud2_cdr(const uint8_t* data, size_t size) {
    std::vector<PointXYZ> pts;
    if (size < 4) return pts;

    // Skip CDR encapsulation header (4 bytes)
    const uint8_t* p = data + 4;
    size_t remaining = size - 4;

    // ROS2 PointCloud2 CDR layout (simplified):
    //   Header: stamp(8) + frame_id(string: 4+N+padding)
    //   height(u32) width(u32) fields(...) is_bigendian(u8) point_step(u32)
    //   row_step(u32) data(sequence: 4+N) is_dense(u8)
    //
    // We scan for the raw point data by finding point_step and data length.
    // Heuristic: locate the large data blob at the end of the message.

    // Quick approach: search backwards for the data section.
    // The data section is a CDR sequence: length(u32) followed by raw bytes.
    // point_step is typically 16 (XYZI), 32, or 48.
    // We try to decode from the end.

    if (remaining < 32) return pts;

    // Alternative robust approach: try common Velodyne point_step values
    // and validate that the data length is divisible by point_step.
    for (uint32_t point_step : {16u, 32u, 48u, 12u, 24u}) {
        // Scan for a u32 = N where N is divisible by point_step and
        // N matches the remaining bytes after that u32.
        for (size_t off = 32; off + 4 < remaining; ++off) {
            uint32_t seq_len = 0;
            std::memcpy(&seq_len, p + off, 4);
            if (seq_len == 0 || seq_len > remaining - off - 4) continue;
            if (seq_len % point_step != 0) continue;
            // Verify the remaining bytes after the sequence are small (is_dense + padding)
            size_t after = remaining - off - 4 - seq_len;
            if (after > 8) continue;

            uint32_t n_points = seq_len / point_step;
            if (n_points < 10 || n_points > 500000) continue;

            const uint8_t* cloud_data = p + off + 4;
            pts.reserve(n_points);
            for (uint32_t i = 0; i < n_points; ++i) {
                PointXYZ pt;
                std::memcpy(&pt.x, cloud_data + i * point_step + 0, 4);
                std::memcpy(&pt.y, cloud_data + i * point_step + 4, 4);
                std::memcpy(&pt.z, cloud_data + i * point_step + 8, 4);
                if (std::isfinite(pt.x) && std::isfinite(pt.y) && std::isfinite(pt.z))
                    pts.push_back(pt);
            }
            if (pts.size() >= 10) return pts;
            pts.clear();
        }
    }

    return pts;
}

// ---------------------------------------------------------------------------
// Simple point-to-point ICP (Eigen only, no PCL dependency).
// ---------------------------------------------------------------------------
inline Eigen::Matrix4d simple_icp(
    const std::vector<PointXYZ>& source,
    const std::vector<PointXYZ>& target,
    int max_iterations = 20,
    double tolerance = 1e-5)
{
    if (source.empty() || target.empty())
        return Eigen::Matrix4d::Identity();

    // Downsample both clouds for efficiency
    auto downsample = [](const std::vector<PointXYZ>& in, size_t max_pts) {
        if (in.size() <= max_pts) return in;
        std::vector<PointXYZ> out;
        out.reserve(max_pts);
        size_t step = in.size() / max_pts;
        for (size_t i = 0; i < in.size() && out.size() < max_pts; i += step)
            out.push_back(in[i]);
        return out;
    };

    auto src = downsample(source, 2000);
    auto tgt = downsample(target, 5000);

    // Convert to Eigen matrices
    Eigen::MatrixXd S(3, src.size()), T(3, tgt.size());
    for (size_t i = 0; i < src.size(); ++i)
        S.col(i) = Eigen::Vector3d(src[i].x, src[i].y, src[i].z);
    for (size_t i = 0; i < tgt.size(); ++i)
        T.col(i) = Eigen::Vector3d(tgt[i].x, tgt[i].y, tgt[i].z);

    Eigen::Matrix4d transform = Eigen::Matrix4d::Identity();

    for (int iter = 0; iter < max_iterations; ++iter) {
        // Find nearest neighbours (brute force on downsampled clouds)
        Eigen::MatrixXd matched_tgt(3, S.cols());
        for (int i = 0; i < S.cols(); ++i) {
            double min_dist = std::numeric_limits<double>::max();
            int best_j = 0;
            for (int j = 0; j < T.cols(); ++j) {
                double d = (S.col(i) - T.col(j)).squaredNorm();
                if (d < min_dist) { min_dist = d; best_j = j; }
            }
            matched_tgt.col(i) = T.col(best_j);
        }

        // Compute centroids
        Eigen::Vector3d c_src = S.rowwise().mean();
        Eigen::Vector3d c_tgt = matched_tgt.rowwise().mean();

        // Centered points
        Eigen::MatrixXd S_c = S.colwise() - c_src;
        Eigen::MatrixXd T_c = matched_tgt.colwise() - c_tgt;

        // SVD for optimal rotation
        Eigen::Matrix3d H = S_c * T_c.transpose();
        Eigen::JacobiSVD<Eigen::Matrix3d> svd(H, Eigen::ComputeFullU | Eigen::ComputeFullV);
        Eigen::Matrix3d R = svd.matrixV() * svd.matrixU().transpose();

        // Ensure proper rotation (det = +1)
        if (R.determinant() < 0) {
            Eigen::Matrix3d V = svd.matrixV();
            V.col(2) *= -1;
            R = V * svd.matrixU().transpose();
        }

        Eigen::Vector3d t = c_tgt - R * c_src;

        // Update transform
        Eigen::Matrix4d delta = Eigen::Matrix4d::Identity();
        delta.block<3,3>(0,0) = R;
        delta.block<3,1>(0,3) = t;
        transform = delta * transform;

        // Apply to source
        S = (R * S).colwise() + t;

        // Check convergence
        if (t.norm() < tolerance && Eigen::AngleAxisd(R).angle() < tolerance)
            break;
    }

    return transform;
}

// ---------------------------------------------------------------------------
// KimeraMultiRunner
// ---------------------------------------------------------------------------
class KimeraMultiRunner {
public:
    KimeraMultiRunner() = default;
    ~KimeraMultiRunner() { shutdown(); }

    void initialize(const Config& config) {
        config_ = config;

        backend_ = create_storage_backend(config.backend);
        std::filesystem::create_directories(config.db_path);
        backend_->open(config.db_path);

        // Build the set of accepted topics per robot.
        // Topic registration with the backend is deferred to the first
        // write() for each topic so that fixed-size values match the
        // actual CDR payload sizes from the S3E dataset.
        for (auto& robot : config.robots) {
            std::string imu_topic   = "/" + robot + "/correct_imu";
            std::string lidar_topic = "/" + robot + "/velodyne_points";
            std::string gps_topic   = "/" + robot + "/fix";

            robots_[robot] = RobotState{};
            registered_topics_.insert(imu_topic);
            registered_topics_.insert(lidar_topic);
            registered_topics_.insert(gps_topic);
        }

        logger_ = std::make_unique<MetricLogger>(config.output_dir);
        logger_->set_backend(backend_.get());
        initialized_ = true;

        std::cout << "[KimeraMultiRunner] Initialized with " << config.robots.size()
                  << " robots, backend=" << config.backend
                  << ", merge_interval=" << config.merge_interval_sec << "s\n";
    }

    /// Process a single sensor message from the dataset.
    void process_sensor_data(const SensorMessage& msg) {
        if (!initialized_) return;

        // Only process topics we've registered
        if (registered_topics_.find(msg.topic) == registered_topics_.end())
            return;

        // Lazily register the topic on the first message so that the
        // fixed_size parameter matches the real CDR payload exactly.
        lazy_register_topic(msg);

        auto write_start = std::chrono::steady_clock::now();
        backend_->write(msg.topic, msg.timestamp_ns,
                        msg.payload.data(), msg.payload.size());
        auto write_end = std::chrono::steady_clock::now();
        logger_->log_write_latency(
            std::chrono::duration<double, std::micro>(write_end - write_start).count());
        ++total_messages_;

        {
            std::lock_guard<std::mutex> lk(state_mu_);
            robots_[msg.robot].payload_bytes_written += msg.payload.size();
        }

        feed_sensor_only(msg);
    }

    /// Write sensor data to the storage backend only (no processing).
    /// Used by the concurrent writer threads.
    void write_to_backend(const SensorMessage& msg) {
        if (!initialized_) return;
        if (registered_topics_.find(msg.topic) == registered_topics_.end())
            return;
        lazy_register_topic(msg);
        auto write_start = std::chrono::steady_clock::now();
        backend_->write(msg.topic, msg.timestamp_ns,
                        msg.payload.data(), msg.payload.size());
        auto write_end = std::chrono::steady_clock::now();
        logger_->log_write_latency(
            std::chrono::duration<double, std::micro>(write_end - write_start).count());
        ++total_messages_;

        {
            std::lock_guard<std::mutex> lk(state_mu_);
            robots_[msg.robot].payload_bytes_written += msg.payload.size();
        }
    }

    /// Feed sensor data for processing only (no backend write).
    /// Used by the concurrent reader threads.
    void feed_sensor_only(const SensorMessage& msg) {
        if (!initialized_) return;

        // Track per-robot state
        {
            std::lock_guard<std::mutex> lk(state_mu_);
            robots_[msg.robot].last_ts = msg.timestamp_ns;
        }

        // Track LiDAR frame timestamps for throughput calculation
        if (msg.topic.find("velodyne_points") != std::string::npos) {
            size_t lidar_count = 0;
            {
                std::lock_guard<std::mutex> lk(state_mu_);
                auto& state = robots_[msg.robot];
                state.lidar_timestamps.push_back(msg.timestamp_ns);
                lidar_count = state.lidar_timestamps.size();
            }
            logger_->log_frame(msg.timestamp_ns, merging_);

            // Periodically sample memory
            if (lidar_count % 50 == 0) {
                logger_->sample_memory();
                sample_per_robot_memory();
            }
        }

        // Check if we should trigger a map merge (serial mode only;
        // in concurrent mode the merge thread handles this)
        if (!merging_ && config_.exec_mode == "serial") {
            check_merge_trigger(msg.timestamp_ns);
        }
    }

    /// Trigger a map merge explicitly (used by concurrent merge thread).
    void trigger_merge_if_due(uint64_t current_ts) {
        if (!merging_) {
            check_merge_trigger(current_ts);
        }
    }

    /// Check if a merge is due and consume the trigger (returns robot pair).
    /// Used by concurrent_stress mode to separate the trigger check from
    /// the actual merge execution, allowing N threads to execute the same
    /// merge simultaneously.
    std::optional<std::pair<std::string, std::string>>
    check_and_consume_merge(uint64_t current_ts) {
        std::lock_guard<std::mutex> lk(merge_mu_);
        if (last_merge_ts_ == 0) {
            last_merge_ts_ = current_ts;
            return std::nullopt;
        }
        double elapsed_sec = static_cast<double>(current_ts - last_merge_ts_) * 1e-9;
        if (elapsed_sec < config_.merge_interval_sec)
            return std::nullopt;
        auto& robots = config_.robots;
        if (robots.size() < 2) return std::nullopt;
        size_t a = merge_pair_idx_ % robots.size();
        size_t b = (merge_pair_idx_ + 1) % robots.size();
        ++merge_pair_idx_;
        last_merge_ts_ = current_ts;
        return std::make_pair(robots[a], robots[b]);
    }

    /// Access the metric logger for external write-latency logging.
    MetricLogger& metric_logger() { return *logger_; }

    /// Access the storage backend.
    StorageBackend& storage_backend() { return *backend_; }

    /// Get the latest timestamp across all robots.
    uint64_t latest_timestamp() const {
        uint64_t max_ts = 0;
        std::lock_guard<std::mutex> lk(state_mu_);
        for (auto& [name, state] : robots_)
            if (state.last_ts > max_ts) max_ts = state.last_ts;
        return max_ts;
    }

    /// Export the final merged 3D map.
    MultiSlamMetrics export_metrics() {
        logger_->sample_memory();
        sample_per_robot_memory();

        // Aggregate metrics first (fast), before the expensive map export
        auto m = logger_->aggregate();
        m.total_messages = total_messages_;
        m.extras["failed_merges"] = std::to_string(failed_merges_.load());

        // Export detailed CSVs (fast)
        logger_->export_latency_csv(config_.output_dir + "/query_latency.csv");
        logger_->export_merge_csv(config_.output_dir + "/merge_events.csv");

        // Build the final merged point cloud (slow — may read all LiDAR back)
        if (config_.export_merged_map) {
            std::string map_path = config_.output_dir + "/merged_map.ply";
            export_merged_map(map_path);
            std::cout << "[KimeraMultiRunner] Merged map exported to: " << map_path << "\n";
        }

        return m;
    }

    void shutdown() {
        if (backend_) backend_->close();
        initialized_ = false;
    }

    std::string name() const { return "KimeraMultiRunner"; }

private:
    // -----------------------------------------------------------------------
    // Per-robot state
    // -----------------------------------------------------------------------
    struct RobotState {
        uint64_t last_ts = 0;
        std::vector<uint64_t> lidar_timestamps;
        size_t payload_bytes_written = 0;
        // Accumulated local map points (from last merge to now)
        std::vector<PointXYZ> local_map;
    };

    // -----------------------------------------------------------------------
    // Lazy topic registration & per-robot memory profiling
    // -----------------------------------------------------------------------
    void lazy_register_topic(const SensorMessage& msg) {
        std::lock_guard<std::mutex> lk(topic_reg_mu_);
        if (topic_registered_.find(msg.topic) != topic_registered_.end())
            return;
        bool is_lidar = (msg.topic.find("velodyne_points") != std::string::npos);
        backend_->register_topic(msg.topic, !is_lidar,
                                 is_lidar ? 0 : static_cast<uint32_t>(msg.payload.size()));
        topic_registered_.insert(msg.topic);
    }

    void sample_per_robot_memory() {
        // Distribute total backend memory proportionally across robots based
        // on their share of payload bytes written.
        double backend_mb = logger_->current_backend_mb();
        std::lock_guard<std::mutex> lk(state_mu_);
        size_t total_payload_bytes = 0;
        for (const auto& [robot, state] : robots_) {
            total_payload_bytes += state.payload_bytes_written;
        }
        for (auto& [robot, state] : robots_) {
            double ram_mb = 0.0;
            if (total_payload_bytes > 0) {
                double share = static_cast<double>(state.payload_bytes_written) /
                               static_cast<double>(total_payload_bytes);
                ram_mb = backend_mb * share;
            }
            logger_->log_robot_ram(robot, ram_mb);
        }
    }

    // -----------------------------------------------------------------------
    // Map merge trigger & execution
    // -----------------------------------------------------------------------
    void check_merge_trigger(uint64_t current_ts) {
        std::string robot_a, robot_b;
        {
            std::lock_guard<std::mutex> lk(merge_mu_);
            if (last_merge_ts_ == 0) {
                last_merge_ts_ = current_ts;
                return;
            }

            double elapsed_sec = static_cast<double>(current_ts - last_merge_ts_) * 1e-9;
            if (elapsed_sec < config_.merge_interval_sec)
                return;

            // Select a pair of robots for merging (round-robin)
            auto& robots = config_.robots;
            if (robots.size() < 2) return;

            size_t a = merge_pair_idx_ % robots.size();
            size_t b = (merge_pair_idx_ + 1) % robots.size();
            ++merge_pair_idx_;
            last_merge_ts_ = current_ts;
            robot_a = robots[a];
            robot_b = robots[b];
        }
        // Heavy I/O outside the merge bookkeeping lock
        execute_map_merge(robot_a, robot_b, current_ts);
    }

public:
    /// Perform a random historical range_query to simulate concurrent read
    /// stress from other robots, WITHOUT running ICP or modifying the map.
    /// Used by background stress threads while the main merge thread does
    /// the actual ICP-based merge.
    void perform_stress_read(uint64_t current_ts) {
        // Pick a random robot and query its historical LiDAR data
        auto& robots = config_.robots;
        if (robots.empty()) return;
        thread_local std::mt19937 rng(
            std::hash<std::thread::id>{}(std::this_thread::get_id()));
        std::uniform_int_distribution<size_t> dist(0, robots.size() - 1);
        const auto& robot = robots[dist(rng)];
        std::string topic = "/" + robot + "/velodyne_points";

        uint64_t window_ns = static_cast<uint64_t>(
            config_.merge_history_scans * 0.1 * 1e9);
        // Randomize the query window within the available history
        std::uniform_int_distribution<uint64_t> ts_jitter(0, window_ns);
        uint64_t jitter = ts_jitter(rng);
        uint64_t end_ts = (current_ts > jitter) ? (current_ts - jitter) : current_ts;
        uint64_t start_ts = (end_ts > window_ns) ? (end_ts - window_ns) : 0;

        auto read_start = std::chrono::steady_clock::now();
        auto msgs = backend_->range_query(topic, start_ts, end_ts);
        auto read_end = std::chrono::steady_clock::now();
        double read_us = std::chrono::duration<double, std::micro>(
            read_end - read_start).count();
        logger_->log_read_latency(read_us);
        // Log the query latency for diagnostic purposes
        logger_->log_latency("stress_read", read_us, msgs.size());
    }

    /// Execute a map merge between two robots (thread-safe).
public:
    void execute_map_merge(const std::string& robot_a,
                           const std::string& robot_b,
                           uint64_t trigger_ts) {
        merging_ = true;
        logger_->begin_merge();

        std::cout << "[KimeraMultiRunner] MAP MERGE: " << robot_a
                  << " <-> " << robot_b << " at ts=" << trigger_ts << "\n";

        MergeEvent ev{};
        ev.trigger_ts_ns = trigger_ts;
        ev.robot_a = robot_a;
        ev.robot_b = robot_b;

        // Phase 1a: Pure storage I/O (SYNC LATENCY — range_query only)
        auto sync_start = std::chrono::steady_clock::now();

        auto io_a = read_historical_messages(robot_a, trigger_ts);
        auto io_b = read_historical_messages(robot_b, trigger_ts);

        auto sync_end = std::chrono::steady_clock::now();
        ev.sync_latency_ms = std::chrono::duration<double, std::milli>(
            sync_end - sync_start).count();
        ev.messages_read = io_a.size() + io_b.size();

        // Phase 1b: CPU-heavy deserialization (NOT part of sync latency)
        auto pts_a = parse_messages_to_points(io_a);
        auto pts_b = parse_messages_to_points(io_b);

        // Phase 2: ICP alignment (or corruption penalty if reads failed)
        auto icp_start = std::chrono::steady_clock::now();
        if (!pts_a.empty() && !pts_b.empty()) {
            auto T = simple_icp(pts_b, pts_a);
            // Apply transform to robot_b's points and merge
            std::vector<PointXYZ> transformed;
            transformed.reserve(pts_b.size());
            for (auto& pt : pts_b) {
                Eigen::Vector4d p(pt.x, pt.y, pt.z, 1.0);
                Eigen::Vector4d tp = T * p;
                transformed.push_back({static_cast<float>(tp(0)),
                                       static_cast<float>(tp(1)),
                                       static_cast<float>(tp(2))});
            }
            {
                std::lock_guard<std::mutex> lk(cloud_mu_);
                merged_cloud_.insert(merged_cloud_.end(),
                                     transformed.begin(), transformed.end());
                merged_cloud_.insert(merged_cloud_.end(),
                                     pts_a.begin(), pts_a.end());
                // Debounced voxel downsample: only compact after a significant
                // batch of new unique points are added, not continuously.
                if (merged_cloud_.size() > 20'000'000 &&
                    merged_cloud_.size() > last_compact_size_ * 2) {
                    compact_merged_cloud_locked();
                    last_compact_size_ = merged_cloud_.size();
                }
            }
        } else {
            // Merge FAILED — backend returned empty data (stall/drop).
            // Inject corruption noise to penalize the output map quality,
            // preventing artificially high F-Score from sparse-but-clean maps.
            ++failed_merges_;

            // Use the non-empty cloud (if any) as centroid, else origin.
            auto& src = pts_a.empty() ? pts_b : pts_a;
            float cx = 0.f, cy = 0.f, cz = 0.f;
            if (!src.empty()) {
                for (auto& pt : src) { cx += pt.x; cy += pt.y; cz += pt.z; }
                cx /= src.size(); cy /= src.size(); cz /= src.size();
            }

            // Generate random noise points around the centroid.
            constexpr size_t PENALTY_POINTS = 500;
            constexpr float  NOISE_RADIUS   = 5.0f;  // meters
            std::mt19937 rng(static_cast<unsigned>(trigger_ts & 0xFFFFFFFF));
            std::normal_distribution<float> dist(0.0f, NOISE_RADIUS);
            std::vector<PointXYZ> noise(PENALTY_POINTS);
            for (auto& pt : noise) {
                pt.x = cx + dist(rng);
                pt.y = cy + dist(rng);
                pt.z = cz + dist(rng);
            }
            {
                std::lock_guard<std::mutex> lk(cloud_mu_);
                merged_cloud_.insert(merged_cloud_.end(), noise.begin(), noise.end());
            }
            std::cout << "  ** MERGE FAILED (empty read) — injected "
                      << PENALTY_POINTS << " corruption points\n";
        }
        auto icp_end = std::chrono::steady_clock::now();
        ev.icp_latency_ms = std::chrono::duration<double, std::milli>(
            icp_end - icp_start).count();

        logger_->log_merge_event(ev);
        logger_->end_merge();
        merging_ = false;

        std::cout << "  sync_latency=" << std::fixed << std::setprecision(1)
                  << ev.sync_latency_ms << "ms, msgs_read=" << ev.messages_read
                  << ", icp=" << ev.icp_latency_ms << "ms\n";
    }

private:
    /// Voxel-downsample merged_cloud_ in-place. Caller must hold cloud_mu_.
    void compact_merged_cloud_locked() {
        constexpr float VOXEL = 0.1f;
        auto voxel_key = [](const PointXYZ& p) -> uint64_t {
            int32_t ix = static_cast<int32_t>(std::floor(p.x / VOXEL));
            int32_t iy = static_cast<int32_t>(std::floor(p.y / VOXEL));
            int32_t iz = static_cast<int32_t>(std::floor(p.z / VOXEL));
            return (static_cast<uint64_t>(static_cast<uint32_t>(ix)) << 42) |
                   (static_cast<uint64_t>(static_cast<uint32_t>(iy)) << 21) |
                    static_cast<uint64_t>(static_cast<uint32_t>(iz));
        };
        std::unordered_set<uint64_t> seen;
        size_t j = 0;
        for (size_t i = 0; i < merged_cloud_.size(); ++i) {
            if (seen.insert(voxel_key(merged_cloud_[i])).second)
                merged_cloud_[j++] = merged_cloud_[i];
        }
        size_t before = merged_cloud_.size();
        merged_cloud_.resize(j);
        merged_cloud_.shrink_to_fit();
        std::cout << "[KimeraMultiRunner] Compacted merged cloud: "
                  << before << " -> " << j << " points\n";
    }

    /// Read raw historical LiDAR messages from the storage backend (I/O only).
    /// No CDR parsing — used for the pure I/O sync latency measurement.
    std::vector<StorageMessage> read_historical_messages(
        const std::string& robot, uint64_t current_ts) {
        std::string topic = "/" + robot + "/velodyne_points";

        uint64_t window_ns = static_cast<uint64_t>(
            config_.merge_history_scans * 0.1 * 1e9);
        uint64_t start_ts = (current_ts > window_ns) ? (current_ts - window_ns) : 0;

        std::vector<StorageMessage> msgs;
        {
            MetricLogger::ScopedTimer timer(*logger_, "merge_sync");
            auto read_start = std::chrono::steady_clock::now();
            msgs = backend_->range_query(topic, start_ts, current_ts);
            auto read_end = std::chrono::steady_clock::now();
            double read_us = std::chrono::duration<double, std::micro>(
                read_end - read_start).count();
            logger_->log_read_latency(read_us);
            timer.set_result_count(msgs.size());
        }
        return msgs;
    }

    /// Parse raw StorageMessages into point clouds (CPU-intensive).
    static std::vector<PointXYZ> parse_messages_to_points(
        const std::vector<StorageMessage>& msgs) {
        std::vector<PointXYZ> all_points;
        for (auto& m : msgs) {
            auto pts = parse_pointcloud2_cdr(m.data.data(), m.data.size());
            all_points.insert(all_points.end(), pts.begin(), pts.end());
        }
        return all_points;
    }

    /// Read historical LiDAR scans for a robot from the storage backend.
    /// Returns (points, message_count).
    std::pair<std::vector<PointXYZ>, size_t> read_historical_lidar(
        const std::string& robot, uint64_t current_ts) {
        std::string topic = "/" + robot + "/velodyne_points";
        auto& state = robots_[robot];

        // Determine the time window: read the last N scans
        // At ~10 Hz, merge_history_scans=50 covers ~5 seconds of data
        uint64_t window_ns = static_cast<uint64_t>(
            config_.merge_history_scans * 0.1 * 1e9);
        uint64_t start_ts = (current_ts > window_ns) ? (current_ts - window_ns) : 0;

        // STRICT SCOPE: Only measure actual storage I/O, not CPU-heavy
        // point cloud deserialization that follows.
        std::vector<StorageMessage> msgs;
        {
            MetricLogger::ScopedTimer timer(*logger_, "merge_sync");
            auto read_start = std::chrono::steady_clock::now();
            msgs = backend_->range_query(topic, start_ts, current_ts);
            auto read_end = std::chrono::steady_clock::now();
            double read_us = std::chrono::duration<double, std::micro>(
                read_end - read_start).count();
            logger_->log_read_latency(read_us);
            timer.set_result_count(msgs.size());
        }

        // CPU-intensive deserialization is completely outside the timer scope
        std::vector<PointXYZ> all_points;
        for (auto& m : msgs) {
            auto pts = parse_pointcloud2_cdr(m.data.data(), m.data.size());
            all_points.insert(all_points.end(), pts.begin(), pts.end());
        }

        return {std::move(all_points), msgs.size()};
    }

    // -----------------------------------------------------------------------
    // Map export (PLY format)
    // -----------------------------------------------------------------------
    void export_merged_map(const std::string& path) {
        // If merged_cloud_ is empty (no merges happened), build from all stored data
        if (merged_cloud_.empty()) {
            std::cout << "[KimeraMultiRunner] No merges occurred; "
                      << "building map from all stored LiDAR data...\n";
            for (auto& robot : config_.robots) {
                std::string topic = "/" + robot + "/velodyne_points";
                auto& state = robots_[robot];
                if (state.lidar_timestamps.empty()) continue;

                uint64_t t0 = state.lidar_timestamps.front();
                uint64_t t1 = state.lidar_timestamps.back();
                auto msgs = backend_->range_query(topic, t0, t1);
                for (auto& m : msgs) {
                    auto pts = parse_pointcloud2_cdr(m.data.data(), m.data.size());
                    merged_cloud_.insert(merged_cloud_.end(), pts.begin(), pts.end());
                }
            }
        }

        // Voxel-grid downsample to keep the PLY manageable.
        // Use 0.1m voxel size — fine enough for Chamfer/F-score evaluation.
        constexpr float VOXEL = 0.1f;
        auto voxel_key = [&](const PointXYZ& p) -> uint64_t {
            int32_t ix = static_cast<int32_t>(std::floor(p.x / VOXEL));
            int32_t iy = static_cast<int32_t>(std::floor(p.y / VOXEL));
            int32_t iz = static_cast<int32_t>(std::floor(p.z / VOXEL));
            // Pack three 21-bit ints into a 64-bit key
            return (static_cast<uint64_t>(static_cast<uint32_t>(ix)) << 42) |
                   (static_cast<uint64_t>(static_cast<uint32_t>(iy)) << 21) |
                    static_cast<uint64_t>(static_cast<uint32_t>(iz));
        };

        std::unordered_set<uint64_t> seen;
        std::vector<PointXYZ> downsampled;
        downsampled.reserve(merged_cloud_.size() / 4);
        for (auto& pt : merged_cloud_) {
            auto k = voxel_key(pt);
            if (seen.insert(k).second) {
                downsampled.push_back(pt);
            }
        }

        std::cout << "[KimeraMultiRunner] Downsampled " << merged_cloud_.size()
                  << " -> " << downsampled.size() << " points (voxel=" << VOXEL << "m)\n";

        // Write binary PLY for speed and smaller file size
        std::ofstream f(path, std::ios::binary);
        f << "ply\nformat binary_little_endian 1.0\n"
          << "element vertex " << downsampled.size() << "\n"
          << "property float x\nproperty float y\nproperty float z\n"
          << "end_header\n";
        f.write(reinterpret_cast<const char*>(downsampled.data()),
                downsampled.size() * sizeof(PointXYZ));

        std::cout << "[KimeraMultiRunner] Exported " << downsampled.size()
                  << " points to " << path << "\n";
    }

    // -----------------------------------------------------------------------
    // State
    // -----------------------------------------------------------------------
    Config config_;
    bool initialized_ = false;
    std::atomic<bool> merging_{false};

    std::unique_ptr<StorageBackend> backend_;
    std::unique_ptr<MetricLogger> logger_;

    std::unordered_map<std::string, RobotState> robots_;
    std::unordered_set<std::string> registered_topics_;
    std::unordered_set<std::string> topic_registered_;  // tracks backend registration
    std::mutex topic_reg_mu_;  // protects topic_registered_ in concurrent mode
    mutable std::mutex state_mu_;

    // Merge bookkeeping
    std::mutex merge_mu_;           // protects last_merge_ts_ / merge_pair_idx_
    uint64_t last_merge_ts_ = 0;
    size_t merge_pair_idx_ = 0;

    // Global merged point cloud
    std::mutex cloud_mu_;           // protects merged_cloud_ in concurrent mode
    std::vector<PointXYZ> merged_cloud_;
    size_t last_compact_size_ = 0;  // debounce: skip compaction until cloud doubles
    std::atomic<size_t> failed_merges_{0};  // merges that returned empty data

    std::atomic<size_t> total_messages_{0};
};

}  // namespace multi_slam

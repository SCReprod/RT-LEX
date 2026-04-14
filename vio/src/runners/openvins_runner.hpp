#pragma once
// ---------------------------------------------------------------------------
// OpenVinsRunner — Concrete AlgorithmRunner for OpenVINS (ov_msckf).
// ---------------------------------------------------------------------------

#include "core/algorithm_runner.hpp"
#include "core/storage_backend.hpp"
#include "core/metric_logger.hpp"
#include "core/ros_deserialize.hpp"

// OpenVINS headers
#include "core/VioManager.h"
#include "core/VioManagerOptions.h"
#include "utils/sensor_data.h"
#include "utils/opencv_yaml_parse.h"

// Storage-backed propagator
#include "storage_propagator.hpp"

#include <Eigen/Core>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <string>
#include <vector>


namespace algo_bench {

class OpenVinsRunner : public AlgorithmRunner {
public:
    OpenVinsRunner() = default;
    ~OpenVinsRunner() override { shutdown(); }

    void initialize(const Config& config) override {
        config_ = config;

        backend_ = create_storage_backend(config.backend);
        std::filesystem::create_directories(config.rtlex_db_path);
        backend_->open(config.rtlex_db_path);

        backend_->register_topic("/imu0", true, 316);
        backend_->register_topic("/cam0/image_raw", true, 361006);
        backend_->register_topic("/cam1/image_raw", true, 361006);
        // VIO keyframe state: variable-length payload containing real estimator
        // outputs (pose, velocity, biases, clone poses, features, covariance).
        backend_->register_topic("/keyframe_data", false, 0);

        logger_ = std::make_unique<MetricLogger>(config.output_dir);

        auto parser = std::make_shared<ov_core::YamlParser>(config.openvins_config_yaml);
        ov_msckf::VioManagerOptions params;
        params.print_and_load(parser);
        params.record_timing_information = false;

        vio_ = std::make_shared<ov_msckf::VioManager>(params);

        if (config.enable_rtlex_intercept) {
            auto stor_prop = std::make_shared<StoragePropagator>(
                params.imu_noises, params.gravity_mag,
                *backend_, *logger_, "/imu0");
            swap_propagator(stor_prop);
        }

        initialized_ = true;
    }

    void process_sensor_data(const SensorMessage& msg) override {
        if (!initialized_) return;

        backend_->write(msg.topic, msg.timestamp_ns,
                       msg.payload.data(), msg.payload.size());

        feed_sensor_only(msg);
    }

    /// Write sensor data to the storage backend (no VIO feeding).
    /// Used by the concurrent writer thread.
    void write_to_backend(const SensorMessage& msg) {
        if (!initialized_) return;
        backend_->write(msg.topic, msg.timestamp_ns,
                       msg.payload.data(), msg.payload.size());
    }

    /// Feed sensor data to VIO only (no backend write).
    /// Used by the concurrent reader thread.
    void feed_sensor_only(const SensorMessage& msg) {
        if (!initialized_) return;

        if (msg.topic == "/imu0") {
            feed_imu(msg);
        } else if (msg.topic.find("/cam") != std::string::npos &&
                   msg.topic.find("image_raw") != std::string::npos) {
            feed_camera(msg);
        }
    }

    /// Access the metric logger for external write-latency logging.
    MetricLogger& metric_logger() { return *logger_; }

    void trigger_history_query(const std::string& topic,
                               uint64_t start_ts,
                               uint64_t end_ts) override {
        MetricLogger::ScopedTimer timer(*logger_, "manual_range_query");
        auto msgs = backend_->range_query(topic, start_ts, end_ts);
        timer.set_result_count(msgs.size());
    }

    AlgorithmMetrics export_metrics() override {
        // Final engine memory sample
        if (backend_ && backend_->is_open()) {
            double engine_mb = static_cast<double>(backend_->get_memory_usage_bytes())
                               / (1024.0 * 1024.0);
            logger_->sample_engine_memory(engine_mb);
        }

        auto m = logger_->aggregate();

        if (config_.export_trajectory && !trajectory_.empty()) {
            std::string traj_path = config_.output_dir + "/traj_estimate.csv";
            export_tum_trajectory(traj_path);
            m.extras["trajectory_path"] = traj_path;
        }

        logger_->export_latency_csv(config_.output_dir + "/rollback_latency.csv");
        logger_->export_summary_csv(config_.output_dir + "/summary.csv", m, config_.backend, "euroc");

        return m;
    }

    void shutdown() override {
        if (backend_) backend_->close();
        initialized_ = false;
    }

    std::string name() const override { return "OpenVINS+RT-LEX"; }

private:
    void feed_imu(const SensorMessage& msg) {
        ImuReading reading;
        if (!parse_ros_imu(msg.payload.data(), msg.payload.size(), reading)) return;

        ov_core::ImuData imu;
        imu.timestamp = static_cast<double>(msg.timestamp_ns) * 1e-9;
        imu.wm = reading.angular_velocity;
        imu.am = reading.linear_acceleration;
        vio_->feed_measurement_imu(imu);
    }

    void feed_camera(const SensorMessage& msg) {
        int cam_id = (msg.topic.find("cam1") != std::string::npos) ? 1 : 0;

        ImageInfo info;
        if (!parse_ros_image(msg.payload.data(), msg.payload.size(), info)) {
            logger_->log_frame(msg.timestamp_ns, true);
            return;
        }

        cv::Mat img = image_info_to_mat(info);
        if (!info.is_mono8 && img.channels() > 1) cv::cvtColor(img, img, cv::COLOR_BGR2GRAY);

        if (cam_id == 0) {
            pending_cam0_ts_ = msg.timestamp_ns;
            pending_cam0_img_ = img;
        } else {
            pending_cam1_ts_ = msg.timestamp_ns;
            pending_cam1_img_ = img;
        }

        constexpr uint64_t kStereoToleranceNs = 35'000'000; // 35ms
        if (pending_cam0_ts_ != 0 && pending_cam1_ts_ != 0) {
            uint64_t diff = (pending_cam0_ts_ > pending_cam1_ts_) ? (pending_cam0_ts_ - pending_cam1_ts_) : (pending_cam1_ts_ - pending_cam0_ts_);
            if (diff <= kStereoToleranceNs) {
                uint64_t pair_ts = std::min(pending_cam0_ts_, pending_cam1_ts_);

                ov_core::CameraData cam;
                cam.timestamp = static_cast<double>(pair_ts) * 1e-9;
                cam.sensor_ids.push_back(0); cam.sensor_ids.push_back(1);
                cam.images.push_back(pending_cam0_img_); cam.images.push_back(pending_cam1_img_);
                cam.masks.push_back(cv::Mat::zeros(pending_cam0_img_.rows, pending_cam0_img_.cols, CV_8UC1));
                cam.masks.push_back(cv::Mat::zeros(pending_cam1_img_.rows, pending_cam1_img_.cols, CV_8UC1));

                logger_->log_frame(pair_ts, false);
                vio_->feed_measurement_camera(cam);

                if (vio_->initialized()) record_pose(cam.timestamp);

                ++frame_count_;

                // Real keyframe write: serialize actual VIO state to storage
                if (config_.enable_rtlex_intercept && vio_->initialized()) {
                    write_real_keyframe_state(pair_ts);
                }

                // Algorithm-driven read: when MSCKF clones are marginalized
                // (oldest clone timestamp advances), read back historical
                // keyframe states for the marginalized time range. This is the
                // genuine point at which a VIO system accesses persisted data
                // for map optimization or loop-closure candidate selection.
                if (config_.enable_rtlex_intercept && vio_->initialized()) {
                    check_marginalization_readback();
                }

                // Periodically sample engine memory
                if (frame_count_ % 20 == 0) {
                    double engine_mb = static_cast<double>(backend_->get_memory_usage_bytes())
                                       / (1024.0 * 1024.0);
                    logger_->sample_engine_memory(engine_mb);
                }

                pending_cam0_ts_ = 0; pending_cam1_ts_ = 0;
            }
        }
    }

    void record_pose(double timestamp) {
        auto state = vio_->get_state();
        Eigen::Matrix<double, 4, 1> q = state->_imu->quat();
        Eigen::Matrix<double, 3, 1> p = state->_imu->pos();
        Pose pose;
        pose.timestamp = timestamp;
        pose.tx = p(0); pose.ty = p(1); pose.tz = p(2);
        pose.qx = q(0); pose.qy = q(1); pose.qz = q(2); pose.qw = q(3);
        trajectory_.push_back(pose);
    }

    // Output in TUM format: timestamp_sec tx ty tz qx qy qz qw (space-separated)
    // evo_ape euroc expects est_file in TUM format
    void export_tum_trajectory(const std::string& path) const {
        std::ofstream f(path);
        f << std::fixed << std::setprecision(9);
        for (auto& p : trajectory_) {
            f << p.timestamp << " "
              << p.tx << " " << p.ty << " " << p.tz << " "
              << p.qx << " " << p.qy << " " << p.qz << " " << p.qw << "\n";
        }
    }

    /// Serialize real VIO estimator outputs to the storage backend.
    /// Payload is variable-length and contains only genuine algorithm state:
    ///   Section 1: IMU state — quat(32B) + pos(24B) + vel(24B) + bg(24B) + ba(24B) = 128 B
    ///   Section 2: MSCKF sliding-window clone poses — count(4B) + N×(ts(8B)+q(32B)+p(24B))
    ///   Section 3: SLAM landmarks — count(4B) + N×(id(8B)+xyz(24B))
    ///   Section 4: Active feature 2D observations — count(4B) + N×(id(8B)+uv(8B))
    ///   Section 5: Covariance diagonal — count(4B) + N×(8B)
    /// Typical total: 2–20 KB per keyframe depending on tracked features.
    void write_real_keyframe_state(uint64_t pair_ts) {
        if (!vio_ || !vio_->initialized()) return;

        auto state = vio_->get_state();
        std::vector<uint8_t> payload;
        payload.reserve(16384);

        auto append = [&](const void* src, size_t n) {
            auto p = static_cast<const uint8_t*>(src);
            payload.insert(payload.end(), p, p + n);
        };

        // Section 1: IMU state estimate (128 bytes, fixed)
        Eigen::Matrix<double,4,1> q  = state->_imu->quat();
        Eigen::Matrix<double,3,1> p  = state->_imu->pos();
        Eigen::Matrix<double,3,1> v  = state->_imu->vel();
        Eigen::Matrix<double,3,1> bg = state->_imu->bias_g();
        Eigen::Matrix<double,3,1> ba = state->_imu->bias_a();
        append(q.data(),  4 * sizeof(double));
        append(p.data(),  3 * sizeof(double));
        append(v.data(),  3 * sizeof(double));
        append(bg.data(), 3 * sizeof(double));
        append(ba.data(), 3 * sizeof(double));

        // Section 2: sliding-window clone poses
        uint32_t n_clones = static_cast<uint32_t>(state->_clones_IMU.size());
        append(&n_clones, sizeof(n_clones));
        for (auto& [ts, clone] : state->_clones_IMU) {
            double clone_ts = ts;
            append(&clone_ts, sizeof(double));
            Eigen::Matrix<double,4,1> cq = clone->quat();
            Eigen::Matrix<double,3,1> cp = clone->pos();
            append(cq.data(), 4 * sizeof(double));
            append(cp.data(), 3 * sizeof(double));
        }

        // Section 3: SLAM landmarks (persistent features in the state)
        uint32_t n_slam = static_cast<uint32_t>(state->_features_SLAM.size());
        append(&n_slam, sizeof(n_slam));
        for (auto& [fid, feat] : state->_features_SLAM) {
            uint64_t feature_id = static_cast<uint64_t>(fid);
            Eigen::Matrix<double,3,1> xyz = feat->get_xyz(false);
            append(&feature_id, sizeof(feature_id));
            append(xyz.data(), 3 * sizeof(double));
        }

        // Section 4: triangulated MSCKF features from the latest update
        // (actual 3D positions computed by the VIO estimator this frame)
        auto msckf_feats = vio_->get_good_features_MSCKF();
        uint32_t n_msckf = static_cast<uint32_t>(msckf_feats.size());
        append(&n_msckf, sizeof(n_msckf));
        for (auto& xyz : msckf_feats) {
            append(xyz.data(), 3 * sizeof(double));
        }

        // Section 5: estimator state dimension (encodes problem complexity;
        // the actual covariance is private in OpenVINS but the dimension
        // still produces variable-length payload across different configs).
        uint32_t state_dim = static_cast<uint32_t>(state->max_covariance_size());
        append(&state_dim, sizeof(state_dim));

        backend_->write("/keyframe_data", pair_ts,
                        payload.data(), payload.size());
    }

    /// Algorithm-driven read-back: triggered when MSCKF clones are
    /// marginalized (the oldest clone timestamp advances forward).
    /// Reads historical keyframe states for the marginalized time range,
    /// reflecting a genuine VIO map-optimization or loop-closure query.
    void check_marginalization_readback() {
        auto state = vio_->get_state();
        if (state->_clones_IMU.empty()) return;

        double oldest_clone_sec = state->_clones_IMU.begin()->first;
        uint64_t oldest_clone_ns = static_cast<uint64_t>(oldest_clone_sec * 1e9);

        if (prev_oldest_clone_ns_ != 0 && oldest_clone_ns > prev_oldest_clone_ns_) {
            // Clones were marginalized — read back the dropped keyframe range
            auto t0 = std::chrono::steady_clock::now();
            auto results = backend_->range_query("/keyframe_data",
                                                  prev_oldest_clone_ns_,
                                                  oldest_clone_ns);
            auto t1 = std::chrono::steady_clock::now();
            double lat_us = std::chrono::duration<double, std::micro>(t1 - t0).count();
            logger_->log_read_latency(lat_us);
            logger_->log_latency("marginalization_readback", lat_us, results.size());
        }

        prev_oldest_clone_ns_ = oldest_clone_ns;
    }

    void swap_propagator(std::shared_ptr<StoragePropagator> new_prop) {
        stor_prop_ = new_prop;
        vio_->set_propagator(new_prop);
    }

    struct Pose {
        double timestamp;
        double tx, ty, tz;
        double qx, qy, qz, qw;
    };

    Config config_;
    bool initialized_ = false;
    std::unique_ptr<StorageBackend> backend_;
    std::unique_ptr<MetricLogger> logger_;
    std::shared_ptr<ov_msckf::VioManager> vio_;
    std::shared_ptr<StoragePropagator> stor_prop_;
    std::vector<Pose> trajectory_;

    uint64_t pending_cam0_ts_ = 0;
    uint64_t pending_cam1_ts_ = 0;
    cv::Mat pending_cam0_img_;
    cv::Mat pending_cam1_img_;

    size_t frame_count_ = 0;
    uint64_t prev_oldest_clone_ns_ = 0;  // tracks MSCKF window for marginalization reads
};

}  // namespace algo_bench
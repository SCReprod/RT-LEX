#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>

namespace algo_bench {

// ---------------------------------------------------------------------------
// Sensor message — thin wrapper around raw bytes coming from the dataset
// ---------------------------------------------------------------------------
struct SensorMessage {
    std::string topic;
    uint64_t    timestamp_ns;          // nanoseconds since epoch
    std::vector<uint8_t> payload;      // raw serialised data
};

// ---------------------------------------------------------------------------
// Benchmark configuration
// ---------------------------------------------------------------------------
struct Config {
    // Paths
    std::string dataset_dir;           // converted binary dataset root
    std::string rtlex_db_path;         // where RT-LEX stores its data
    std::string openvins_config_yaml;  // OpenVINS estimator_config.yaml
    std::string output_dir;            // where CSVs / trajectory files go

    // Runtime knobs
    std::string backend           = "memory"; // memory|rtlex|rocksdb|mcap|rosbag|rosfs
    std::string exec_mode         = "serial"; // serial|concurrent
    bool   enable_rtlex_intercept = true;   // force history queries via storage backend
    bool   export_trajectory      = true;   // dump TUM-format trajectory
    size_t imu_buffer_limit       = 0;      // 0 = unlimited in-memory buffer
};

// ---------------------------------------------------------------------------
// Per-query latency sample
// ---------------------------------------------------------------------------
struct LatencySample {
    uint64_t query_start_ns;
    uint64_t query_end_ns;
    double   latency_us;
    size_t   result_count;       // messages returned by range_query
    std::string context;         // e.g. "imu_rollback"
};

// ---------------------------------------------------------------------------
// Aggregated metrics produced by an algorithm runner
// ---------------------------------------------------------------------------
struct AlgorithmMetrics {
    // System metrics
    double peak_ram_mb           = 0.0;
    double avg_query_latency_us  = 0.0;
    double p99_query_latency_us  = 0.0;
    double max_query_latency_us  = 0.0;
    size_t total_queries         = 0;

    // Read latency metrics
    double avg_read_latency_us   = 0.0;
    double p99_read_latency_us   = 0.0;

    // Engine-specific memory (excludes VIO buffers / OS page-cache)
    double engine_ram_mb          = 0.0;

    // Application metrics
    double ate_rmse              = -1.0;   // Absolute Trajectory Error RMSE (m)
    size_t total_frames          = 0;
    size_t dropped_frames        = 0;
    double total_duration_sec    = 0.0;

    // Concurrency metrics
    double p99_write_latency_us  = 0.0;
    std::string exec_mode        = "serial";

    // Run status: "Success" or "Crash"
    std::string status           = "Success";

    // Raw latency samples
    std::vector<LatencySample> latency_samples;

    // Arbitrary key-value extras
    std::unordered_map<std::string, std::string> extras;
};

}  // namespace algo_bench

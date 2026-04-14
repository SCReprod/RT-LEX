#pragma once
// ---------------------------------------------------------------------------
// types.hpp — Shared types for the multi-robot SLAM storage benchmark.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace multi_slam {

// ---------------------------------------------------------------------------
// Sensor message — thin wrapper around raw bytes from the dataset.
// Robot-aware: topic is namespaced, e.g. "/Alpha/velodyne_points".
// ---------------------------------------------------------------------------
struct SensorMessage {
    std::string topic;
    std::string robot;              // "Alpha", "Bob", "Carol"
    uint64_t    timestamp_ns;       // nanoseconds since epoch
    std::vector<uint8_t> payload;   // raw serialised data (CDR or binary)
};

// ---------------------------------------------------------------------------
// Benchmark configuration
// ---------------------------------------------------------------------------
struct Config {
    // Paths
    std::string dataset_dir;           // converted binary dataset root
    std::string db_path;               // where storage engines write data
    std::string output_dir;            // where CSVs / trajectory / maps go

    // Runtime knobs
    std::string backend           = "memory"; // memory|rtlex|rocksdb|mcap|rosbag|rosfs
    std::string exec_mode         = "serial"; // serial|concurrent
    bool   export_merged_map      = true;     // dump PLY/PCD on completion

    // Stress-test knobs
    double playback_speed         = 1.0;      // 0.0 = unthrottled (no sleep_for)
    int    merge_threads          = 1;        // concurrent reader threads per merge

    // Multi-robot parameters
    std::vector<std::string> robots = {"Alpha", "Bob", "Carol"};
    double merge_interval_sec     = 30.0;     // trigger merge every N dataset-seconds
    size_t merge_history_scans    = 50;       // # historical LiDAR scans read per merge

    // S3E-specific
    std::string sequence_name;                // e.g. "S3E_Campus_Road_3"
};

// ---------------------------------------------------------------------------
// Per-query latency sample
// ---------------------------------------------------------------------------
struct LatencySample {
    uint64_t query_start_ns;
    uint64_t query_end_ns;
    double   latency_us;
    size_t   result_count;
    std::string context;       // e.g. "imu_propagation", "merge_sync"
};

// ---------------------------------------------------------------------------
// Record of a single map-merge event
// ---------------------------------------------------------------------------
struct MergeEvent {
    uint64_t trigger_ts_ns;
    std::string robot_a;
    std::string robot_b;
    double sync_latency_ms;        // storage I/O time during merge
    size_t messages_read;          // total messages fetched from storage
    double icp_latency_ms;        // point cloud alignment time
};

// ---------------------------------------------------------------------------
// Aggregated metrics produced by the multi-robot runner
// ---------------------------------------------------------------------------
struct MultiSlamMetrics {
    // System metrics
    double peak_ram_mb           = 0.0;
    double end_to_end_sec        = 0.0;

    // Latency statistics (storage queries)
    double avg_query_latency_us  = 0.0;
    double p99_query_latency_us  = 0.0;
    double max_query_latency_us  = 0.0;
    size_t total_queries         = 0;

    // Throughput
    double normal_fps            = 0.0;   // LiDAR frames/sec during normal ops
    double merge_fps             = 0.0;   // LiDAR frames/sec during merge events
    double throughput_drop_pct   = 0.0;   // (normal - merge) / normal * 100

    // Merge-specific
    double avg_sync_latency_ms   = 0.0;   // mean storage sync time per merge
    size_t total_merges          = 0;

    // Frame counts
    size_t total_frames          = 0;
    size_t total_messages        = 0;

    // Read latency metrics
    double avg_read_latency_us   = 0.0;
    double p99_read_latency_us   = 0.0;

    // Concurrency metrics
    double p99_write_latency_us  = 0.0;
    double max_write_latency_us  = 0.0;
    std::string exec_mode        = "serial";

    // Status flag
    std::string status           = "Success";

    // Per-robot memory (application-level estimation)
    std::unordered_map<std::string, double> per_robot_ram_mb;

    // Raw data
    std::vector<LatencySample> latency_samples;
    std::vector<MergeEvent>    merge_events;

    // Arbitrary extras
    std::unordered_map<std::string, std::string> extras;
};

}  // namespace multi_slam

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ab3dmot_bench {

// ---------------------------------------------------------------------------
// Object state — compact representation of a 3D tracked object.
// Serialised to storage backends as raw bytes.
// ---------------------------------------------------------------------------
struct __attribute__((packed)) ObjectState {
    int32_t  track_id;
    uint64_t timestamp_ns;     // nanoseconds (frame_idx * frame_period_ns)
    float    x, y, z;          // 3D position in camera frame (metres)
    float    l, w, h;          // bounding-box dimensions (metres)
    float    theta;            // yaw angle (radians)
    float    feature_embedding[256]; // ReID appearance feature vector
};
static_assert(sizeof(ObjectState) == 1064, "ObjectState must be tightly packed");

// ---------------------------------------------------------------------------
// KITTI detection — one row from a label file
// ---------------------------------------------------------------------------
struct KittiDetection {
    int         frame;
    int         id;            // ground-truth track ID (-1 for DontCare)
    std::string type;          // Car, Pedestrian, Cyclist, …
    float       truncation;
    int         occlusion;
    float       alpha;
    float       bbox2d[4];     // x1 y1 x2 y2 (pixels)
    float       h, w, l;       // height, width, length (metres) — KITTI order
    float       x, y, z;      // 3D centre in camera frame
    float       ry;            // rotation_y (yaw)
};

// ---------------------------------------------------------------------------
// Benchmark configuration
// ---------------------------------------------------------------------------
struct Config {
    std::string label_dir;          // path to AB3DMOT scripts/KITTI/label/
    std::string db_path;            // temp storage path
    std::string output_dir;         // CSV / log output
    std::string backend   = "memory";
    std::string exec_mode = "concurrent";  // serial | concurrent
    std::string sequence  = "0000";        // KITTI sequence id
    int    read_threads   = 4;             // concurrent history-query readers
    int    history_frames = 30;            // N frames of history to query
    double frame_hz       = 10.0;          // KITTI tracking runs at ~10 Hz
};

// ---------------------------------------------------------------------------
// Per-query latency sample
// ---------------------------------------------------------------------------
struct LatencySample {
    double   latency_us;
    size_t   result_count;
    std::string context;
};

// ---------------------------------------------------------------------------
// Aggregated metrics
// ---------------------------------------------------------------------------
struct BenchmarkMetrics {
    // Timing
    double end_to_end_sec        = 0.0;

    // I/O latency
    double avg_read_latency_us   = 0.0;
    double p99_read_latency_us   = 0.0;
    double avg_write_latency_us  = 0.0;
    double p99_write_latency_us  = 0.0;

    // Throughput
    double writes_per_sec        = 0.0;
    double reads_per_sec         = 0.0;

    // Resource usage
    double peak_ram_mb           = 0.0;
    double engine_ram_mb         = 0.0;
    double avg_cpu_pct           = 0.0;

    // Algorithm
    size_t total_frames          = 0;
    size_t total_tracks          = 0;
    size_t total_write_ops       = 0;
    size_t total_read_ops        = 0;

    // Execution
    std::string exec_mode        = "concurrent";
    std::string status           = "Success";
};

}  // namespace ab3dmot_bench

// ---------------------------------------------------------------------------
// ab3dmot_bench — main entry point.
//
// Usage:
//   ab3dmot_bench --labels <dir>  --sequence <id>
//                 --dbpath <dir>  --output <dir>
//                 [--backend memory|rtlex|rocksdb|mcap|rosbag|rosfs|sqlite]
//                 [--mode serial|concurrent]
//                 [--read_threads <N>]
//                 [--history_frames <N>]
//                 [--hz <double>]
// ---------------------------------------------------------------------------

#include "core/types.hpp"
#include "core/storage_backend.hpp"
#include "core/metric_logger.hpp"
#include "tracker/kitti_reader.hpp"
#include "tracker/tracker.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#ifdef __linux__
#include <sys/resource.h>
#include <fstream>
#endif

// ---------------------------------------------------------------------------
// Globals for signal handling
// ---------------------------------------------------------------------------
static std::atomic<bool> g_interrupted{false};
static ab3dmot_bench::MetricLogger* g_logger_ptr = nullptr;

static void signal_handler(int sig) {
    g_interrupted.store(true, std::memory_order_release);
    if (g_logger_ptr) {
        auto m = g_logger_ptr->aggregate();
        m.status = "Crash(sig" + std::to_string(sig) + ")";
        std::cout << "\n[ab3dmot_bench] === Partial Results (signal " << sig << ") ===\n"
                  << "  Status               : " << m.status << "\n"
                  << "  Peak RAM (MB)        : " << m.peak_ram_mb << "\n"
                  << std::flush;
    }
    std::_Exit(128 + sig);
}

static std::string get_arg(int argc, char** argv, const std::string& flag,
                           const std::string& def = "") {
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == flag) return argv[i + 1];
    return def;
}

// ---------------------------------------------------------------------------
// CPU usage helper (Linux)
// ---------------------------------------------------------------------------
static double get_cpu_usage_pct(
    const std::chrono::steady_clock::time_point& start,
    const struct rusage& ru_start)
{
#ifdef __linux__
    struct rusage ru_end;
    getrusage(RUSAGE_SELF, &ru_end);
    auto wall = std::chrono::steady_clock::now();
    double wall_sec = std::chrono::duration<double>(wall - start).count();
    if (wall_sec <= 0.0) return 0.0;

    auto tv_diff = [](const struct timeval& a, const struct timeval& b) -> double {
        return (a.tv_sec - b.tv_sec) + (a.tv_usec - b.tv_usec) / 1e6;
    };
    double cpu_sec = tv_diff(ru_end.ru_utime, ru_start.ru_utime)
                   + tv_diff(ru_end.ru_stime, ru_start.ru_stime);
    return (cpu_sec / wall_sec) * 100.0;
#else
    (void)start; (void)ru_start;
    return 0.0;
#endif
}

// ---------------------------------------------------------------------------
// Helper: make topic name for a track_id
// ---------------------------------------------------------------------------
static std::string track_topic(int track_id) {
    return "track/" + std::to_string(track_id);
}

// ---------------------------------------------------------------------------
// SERIAL execution — single thread processes write + read sequentially
// ---------------------------------------------------------------------------
static void run_serial(ab3dmot_bench::StorageBackend& backend,
                       ab3dmot_bench::MetricLogger& logger,
                       ab3dmot_bench::KittiReader& reader,
                       ab3dmot_bench::AB3DMOTTracker& tracker,
                       ab3dmot_bench::BenchmarkMetrics& metrics,
                       const ab3dmot_bench::Config& cfg)
{
    const uint64_t frame_period_ns = static_cast<uint64_t>(1e9 / cfg.frame_hz);
    const int history_frames = cfg.history_frames;

    for (int frame = 0; frame <= reader.max_frame(); ++frame) {
        if (g_interrupted.load(std::memory_order_acquire)) break;
        uint64_t ts = static_cast<uint64_t>(frame) * frame_period_ns;

        // --- Perception: run tracker ---
        auto& dets = reader.detections_at(frame);
        auto active_ids = tracker.update(dets);

        // --- Write: append confirmed track states to backend ---
        for (auto& trk : tracker.tracks()) {
            if (!trk.confirmed) continue;
            auto state = tracker.to_object_state(trk, ts);

            auto t0 = std::chrono::steady_clock::now();
            backend.write(track_topic(trk.id), ts,
                          reinterpret_cast<const uint8_t*>(&state),
                          sizeof(state));
            auto t1 = std::chrono::steady_clock::now();
            double lat = std::chrono::duration<double, std::micro>(t1 - t0).count();
            logger.log_write_latency(lat);
        }

        // --- Read: query history for each active track ---
        uint64_t query_start = (frame >= history_frames)
            ? static_cast<uint64_t>(frame - history_frames) * frame_period_ns
            : 0;
        uint64_t query_end = ts;

        for (int tid : active_ids) {
            auto t0 = std::chrono::steady_clock::now();
            auto msgs = backend.range_query(track_topic(tid), query_start, query_end);
            auto t1 = std::chrono::steady_clock::now();
            double lat = std::chrono::duration<double, std::micro>(t1 - t0).count();
            logger.log_read_latency(lat, msgs.size());
        }

        // Periodic engine memory sampling
        if (frame % 50 == 0) {
            logger.sample_memory();
            double eng_mb = static_cast<double>(backend.get_memory_usage_bytes()) / (1024.0 * 1024.0);
            logger.sample_engine_memory(eng_mb);
        }

        if (frame % 100 == 0) {
        }
    }
    std::cout << std::endl;
}

// ---------------------------------------------------------------------------
// Per-frame message for inter-thread communication
// ---------------------------------------------------------------------------
struct FrameResult {
    int      frame;
    uint64_t timestamp_ns;
    std::vector<ab3dmot_bench::ObjectState> states;   // confirmed track states
    std::unordered_set<int> active_ids;                // confirmed track IDs
};

// ---------------------------------------------------------------------------
// CONCURRENT execution:
//   Thread A (Writer): perception + Kalman → write states to backend
//   Thread B..B+N (Readers): history range_query for every active track
// ---------------------------------------------------------------------------
static void run_concurrent(ab3dmot_bench::StorageBackend& backend,
                           ab3dmot_bench::MetricLogger& logger,
                           ab3dmot_bench::KittiReader& reader,
                           ab3dmot_bench::AB3DMOTTracker& tracker,
                           ab3dmot_bench::BenchmarkMetrics& metrics,
                           const ab3dmot_bench::Config& cfg)
{
    const uint64_t frame_period_ns = static_cast<uint64_t>(1e9 / cfg.frame_hz);
    const int history_frames = cfg.history_frames;
    const int read_threads   = cfg.read_threads;

    // Bounded queue: writer → readers
    std::mutex queue_mu;
    std::condition_variable cv_data;
    std::condition_variable cv_space;
    std::queue<FrameResult> frame_queue;
    std::atomic<bool> writer_done{false};
    constexpr size_t kMaxQueueDepth = 60;

    // --- Writer Thread (Thread A): perception + write ---
    std::thread writer_thread([&]() {
        for (int frame = 0; frame <= reader.max_frame(); ++frame) {
            if (g_interrupted.load(std::memory_order_acquire)) break;
            uint64_t ts = static_cast<uint64_t>(frame) * frame_period_ns;

            // Run tracker
            auto& dets = reader.detections_at(frame);
            auto active_ids = tracker.update(dets);

            FrameResult fr;
            fr.frame = frame;
            fr.timestamp_ns = ts;
            fr.active_ids = active_ids;

            // Write confirmed states to backend
            for (auto& trk : tracker.tracks()) {
                if (!trk.confirmed) continue;
                auto state = tracker.to_object_state(trk, ts);

                auto t0 = std::chrono::steady_clock::now();
                backend.write(track_topic(trk.id), ts,
                              reinterpret_cast<const uint8_t*>(&state),
                              sizeof(state));
                auto t1 = std::chrono::steady_clock::now();
                double lat = std::chrono::duration<double, std::micro>(t1 - t0).count();
                logger.log_write_latency(lat);

                fr.states.push_back(state);
            }

            // Push to queue (backpressure)
            {
                std::unique_lock<std::mutex> lk(queue_mu);
                cv_space.wait(lk, [&] { return frame_queue.size() < kMaxQueueDepth; });
                frame_queue.push(std::move(fr));
            }
            cv_data.notify_all();

            // Periodic memory sampling
            if (frame % 50 == 0) {
                logger.sample_memory();
                double eng_mb = static_cast<double>(backend.get_memory_usage_bytes()) / (1024.0 * 1024.0);
                logger.sample_engine_memory(eng_mb);
            }

            if (frame % 100 == 0) {
            }
        }
        writer_done.store(true, std::memory_order_release);
        cv_data.notify_all();
    });

    // --- Reader Threads (Thread B..B+N): concurrent history queries ---
    // Readers share a work queue of (track_id, query_range) tasks.
    struct ReadTask {
        int      track_id;
        uint64_t query_start;
        uint64_t query_end;
    };
    std::mutex task_mu;
    std::condition_variable task_cv;
    std::queue<ReadTask> task_queue;
    std::atomic<bool> readers_stop{false};

    std::vector<std::thread> reader_threads;
    for (int t = 0; t < read_threads; ++t) {
        reader_threads.emplace_back([&]() {
            while (true) {
                ReadTask task;
                {
                    std::unique_lock<std::mutex> lk(task_mu);
                    task_cv.wait(lk, [&] {
                        return !task_queue.empty() || readers_stop.load(std::memory_order_acquire);
                    });
                    if (task_queue.empty() && readers_stop.load(std::memory_order_acquire))
                        break;
                    if (task_queue.empty()) continue;
                    task = std::move(task_queue.front());
                    task_queue.pop();
                }

                auto t0 = std::chrono::steady_clock::now();
                auto msgs = backend.range_query(
                    track_topic(task.track_id), task.query_start, task.query_end);
                auto t1 = std::chrono::steady_clock::now();
                double lat = std::chrono::duration<double, std::micro>(t1 - t0).count();
                logger.log_read_latency(lat, msgs.size());
            }
        });
    }

    // --- Dispatcher: pull from frame_queue, generate read tasks ---
    while (true) {
        FrameResult fr;
        {
            std::unique_lock<std::mutex> lk(queue_mu);
            cv_data.wait(lk, [&] {
                return !frame_queue.empty() || writer_done.load(std::memory_order_acquire);
            });
            if (frame_queue.empty() && writer_done.load(std::memory_order_acquire))
                break;
            if (frame_queue.empty()) continue;
            fr = std::move(frame_queue.front());
            frame_queue.pop();
        }
        cv_space.notify_one();

        // Generate read tasks for this frame's active tracks
        uint64_t query_start = (fr.frame >= history_frames)
            ? static_cast<uint64_t>(fr.frame - history_frames) * frame_period_ns
            : 0;
        uint64_t query_end = fr.timestamp_ns;

        {
            std::lock_guard<std::mutex> lk(task_mu);
            for (int tid : fr.active_ids) {
                task_queue.push({tid, query_start, query_end});
            }
        }
        task_cv.notify_all();
    }

    // Wait for writer
    writer_thread.join();
    std::cout << std::endl;

    // Drain remaining tasks, then stop readers
    while (true) {
        {
            std::lock_guard<std::mutex> lk(task_mu);
            if (task_queue.empty()) break;
        }
        task_cv.notify_all();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    readers_stop.store(true, std::memory_order_release);
    task_cv.notify_all();

    for (auto& t : reader_threads) t.join();
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    std::string labels        = get_arg(argc, argv, "--labels");
    std::string sequence      = get_arg(argc, argv, "--sequence", "0000");
    std::string dbpath        = get_arg(argc, argv, "--dbpath");
    std::string output        = get_arg(argc, argv, "--output");
    std::string backend_name  = get_arg(argc, argv, "--backend", "memory");
    std::string mode          = get_arg(argc, argv, "--mode", "concurrent");
    std::string rthreads_str  = get_arg(argc, argv, "--read_threads", "4");
    std::string hframes_str   = get_arg(argc, argv, "--history_frames", "30");
    std::string hz_str        = get_arg(argc, argv, "--hz", "10.0");

    if (labels.empty() || output.empty()) {
        std::cerr << "Usage: ab3dmot_bench --labels <dir> --sequence <id>\n"
                  << "       --dbpath <dir> --output <dir>\n"
                  << "       [--backend memory|rtlex|rocksdb|mcap|rosbag|rosfs|sqlite]\n"
                  << "       [--mode serial|concurrent]\n"
                  << "       [--read_threads <N>] [--history_frames <N>] [--hz <double>]\n";
        return 1;
    }

    if (mode != "serial" && mode != "concurrent") {
        std::cerr << "[!] Invalid mode: " << mode << "\n";
        return 1;
    }

    ab3dmot_bench::Config cfg;
    cfg.label_dir       = labels;
    cfg.sequence        = sequence;
    cfg.db_path         = dbpath.empty() ? (output + "/db_temp") : dbpath;
    cfg.output_dir      = output;
    cfg.backend         = backend_name;
    cfg.exec_mode       = mode;
    cfg.read_threads    = std::stoi(rthreads_str);
    cfg.history_frames  = std::stoi(hframes_str);
    cfg.frame_hz        = std::stod(hz_str);

    std::filesystem::create_directories(cfg.output_dir);
    std::filesystem::create_directories(cfg.db_path);

    // --- Load KITTI labels ---
    std::string label_file = cfg.label_dir + "/" + cfg.sequence + ".txt";
    if (!std::filesystem::exists(label_file)) {
        std::cerr << "[!] Label file not found: " << label_file << "\n";
        return 1;
    }
    ab3dmot_bench::KittiReader kitti_reader(label_file);

    // --- Create storage backend ---
    auto backend = ab3dmot_bench::create_storage_backend(cfg.backend);
    backend->open(cfg.db_path);
    // Register a single fixed-size topic for all track writes
    // (individual per-track topics will be created dynamically)

    // --- Create metric logger ---
    ab3dmot_bench::MetricLogger logger(cfg.output_dir);
    g_logger_ptr = &logger;
    std::signal(SIGTERM, signal_handler);
    std::signal(SIGINT, signal_handler);

    // --- Create tracker ---
    ab3dmot_bench::AB3DMOTTracker tracker;

    std::cout << "[ab3dmot_bench] " << backend_name
              << " seq=" << cfg.sequence
              << " threads=" << cfg.read_threads
              << " mode=" << mode << "\n";
    std::cout << "[ab3dmot_bench] Frames: " << (kitti_reader.max_frame() + 1)
              << " @ " << cfg.frame_hz << " Hz\n";

    // --- Capture initial resource usage ---
    struct rusage ru_start;
#ifdef __linux__
    getrusage(RUSAGE_SELF, &ru_start);
#endif
    auto wall_start = std::chrono::steady_clock::now();

    // --- Run benchmark ---
    ab3dmot_bench::BenchmarkMetrics metrics;
    std::string run_status = "Success";
    try {
        if (mode == "concurrent") {
            run_concurrent(*backend, logger, kitti_reader, tracker, metrics, cfg);
        } else {
            run_serial(*backend, logger, kitti_reader, tracker, metrics, cfg);
        }
    } catch (const std::exception& e) {
        std::cerr << "[!] Run crashed: " << e.what() << "\n";
        run_status = "Crash";
    } catch (...) {
        std::cerr << "[!] Run crashed with unknown exception\n";
        run_status = "Crash";
    }

    auto wall_end = std::chrono::steady_clock::now();
    double wall_sec = std::chrono::duration<double>(wall_end - wall_start).count();

    // --- Aggregate metrics ---
    logger.sample_memory();
    double eng_mb = static_cast<double>(backend->get_memory_usage_bytes()) / (1024.0 * 1024.0);
    logger.sample_engine_memory(eng_mb);

    metrics = logger.aggregate();
    metrics.end_to_end_sec = wall_sec;
    metrics.total_frames   = static_cast<size_t>(kitti_reader.max_frame() + 1);
    metrics.total_tracks   = static_cast<size_t>(tracker.total_tracks_created());
    metrics.exec_mode      = mode;
    metrics.status         = run_status;
    metrics.avg_cpu_pct    = get_cpu_usage_pct(wall_start, ru_start);

    if (wall_sec > 0.0) {
        metrics.writes_per_sec = static_cast<double>(metrics.total_write_ops) / wall_sec;
        metrics.reads_per_sec  = static_cast<double>(metrics.total_read_ops) / wall_sec;
    }

    // --- Print results (compact) ---
    std::cout << "[ab3dmot_bench] === Results ===\n"
              << "  Status               : " << metrics.status << "\n"
              << "  End-to-End (s)       : " << std::fixed << std::setprecision(3) << metrics.end_to_end_sec << "\n"
              << "  Writes/sec           : " << std::setprecision(1) << metrics.writes_per_sec << "\n"
              << "  Avg Write Lat (us)   : " << std::setprecision(3) << metrics.avg_write_latency_us << "\n"
              << "  Avg Read Lat (us)    : " << metrics.avg_read_latency_us << "\n"
              << "  Engine RAM (MB)      : " << std::setprecision(2) << metrics.engine_ram_mb << "\n";

    // --- Write summary CSV ---
    std::string csv_path = cfg.output_dir + "/ab3dmot_summary.csv";
    logger.export_summary_csv(csv_path, metrics, backend_name, sequence, cfg.read_threads);
    std::cout << "[ab3dmot_bench] Summary CSV: " << csv_path << "\n";

    // --- Cleanup ---
    backend->close();
    return 0;
}

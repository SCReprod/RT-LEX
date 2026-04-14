// ---------------------------------------------------------------------------
// multi_slam_bench — main entry point.
//
// Usage:
//   multi_slam_bench --dataset <dir> --dbpath <dir> --output <dir>
//                    [--backend memory|rtlex|rocksdb|mcap|rosbag|rosfs]
//                    [--sequence <name>]
//                    [--merge-interval <sec>]
//                    [--merge-history <N>]
//                    [--mode serial|concurrent]
//                    [--playback_speed <double>]  (0.0 = unthrottled)
//                    [--merge_threads <int>]       (concurrent merge readers)
// ---------------------------------------------------------------------------

#include "core/types.hpp"
#include "core/s3e_reader.hpp"
#include "runners/kimera_multi_runner.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

// ---------------------------------------------------------------------------
// Crash data preservation — flush partial metrics on SIGTERM/SIGINT
// ---------------------------------------------------------------------------
static std::atomic<bool> g_interrupted{false};
static multi_slam::KimeraMultiRunner* g_runner_ptr = nullptr;
static multi_slam::Config* g_config_ptr = nullptr;

static void signal_handler(int sig) {
    g_interrupted.store(true, std::memory_order_release);
    if (g_runner_ptr && g_config_ptr) {
        auto metrics = g_runner_ptr->export_metrics();
        metrics.status = "Crash(sig" + std::to_string(sig) + ")";
        multi_slam::MetricLogger logger(g_config_ptr->output_dir);
        logger.export_summary_csv(
            g_config_ptr->output_dir + "/multi_summary.csv",
            metrics, g_config_ptr->backend, g_config_ptr->sequence_name);
        std::cout << "\n[multi_slam_bench] === Partial Results (signal " << sig << ") ===\n"
                  << "  End-to-End Time (s)    : " << metrics.end_to_end_sec << "\n"
                  << "  Peak RAM (MB)          : " << metrics.peak_ram_mb << "\n"
                  << std::flush;
    }
    std::_Exit(128 + sig);
}

static std::string get_arg(int argc, char** argv, const std::string& flag,
                           const std::string& def = "") {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == flag) return argv[i + 1];
    }
    return def;
}

// ---------------------------------------------------------------------------
// Serial execution — original behaviour
// ---------------------------------------------------------------------------
static void run_serial(multi_slam::KimeraMultiRunner& runner,
                       multi_slam::S3eReader& reader,
                       multi_slam::MultiSlamMetrics& metrics,
                       size_t total_expected) {
    size_t msg_count = 0;
    auto wall_start = std::chrono::steady_clock::now();

    reader.iterate([&](const multi_slam::SensorMessage& msg) -> bool {
        runner.process_sensor_data(msg);
        ++msg_count;
        if (msg_count % 10000 == 0) {
            std::cout << "  ... processed " << msg_count << " / "
                      << total_expected << " messages\r" << std::flush;
        }
        return true;
    });

    auto wall_end = std::chrono::steady_clock::now();
    double wall_sec = std::chrono::duration<double>(wall_end - wall_start).count();

    std::cout << "\n[multi_slam_bench] Finished: " << msg_count
              << " messages in " << wall_sec << " s\n";

    metrics = runner.export_metrics();
    metrics.end_to_end_sec = wall_sec;
    metrics.exec_mode = "serial";
}

// ---------------------------------------------------------------------------
// Concurrent execution — Streaming dispatcher + N Writers + N Readers + Merge
//
// Instead of pre-loading all messages into memory (which exceeds 16 GB for
// large S3E sequences), a single dispatcher thread reads from the S3eReader
// and pushes messages into per-robot bounded queues.  Each writer thread
// consumes from its feed queue, writes to the storage backend, then hands
// the message to the corresponding reader thread via a second queue.
// ---------------------------------------------------------------------------

// Bounded SPSC-ish queue (single producer, single consumer) with back-pressure.
struct BoundedQueue {
    static constexpr size_t MAX_DEPTH = 256;
    std::mutex mu;
    std::condition_variable cv_space;   // signalled when queue shrinks
    std::condition_variable cv_data;    // signalled when queue grows or done
    std::queue<multi_slam::SensorMessage> q;
    std::atomic<bool> done{false};

    void push(multi_slam::SensorMessage msg) {
        std::unique_lock<std::mutex> lk(mu);
        cv_space.wait(lk, [&] { return q.size() < MAX_DEPTH; });
        q.push(std::move(msg));
        cv_data.notify_one();
    }

    bool pop(multi_slam::SensorMessage& out) {
        std::unique_lock<std::mutex> lk(mu);
        cv_data.wait(lk, [&] {
            return !q.empty() || done.load(std::memory_order_acquire);
        });
        if (q.empty()) return false;
        out = std::move(q.front());
        q.pop();
        cv_space.notify_one();
        return true;
    }

    void signal_done() {
        done.store(true, std::memory_order_release);
        cv_data.notify_all();
    }
};

static void run_concurrent(multi_slam::KimeraMultiRunner& runner,
                           multi_slam::S3eReader& reader,
                           multi_slam::MultiSlamMetrics& metrics,
                           const multi_slam::Config& cfg) {
    const double playback_speed = cfg.playback_speed;
    const int    merge_threads  = cfg.merge_threads;

    // Per-robot queues: dispatcher → writer (feed), writer → reader (read)
    std::unordered_map<std::string, std::shared_ptr<BoundedQueue>> feed_queues;
    std::unordered_map<std::string, std::shared_ptr<BoundedQueue>> read_queues;
    for (const auto& robot : cfg.robots) {
        feed_queues[robot] = std::make_shared<BoundedQueue>();
        read_queues[robot] = std::make_shared<BoundedQueue>();
    }

    std::atomic<bool> all_writers_done{false};
    std::atomic<bool> merge_stop{false};

    auto wall_start = std::chrono::steady_clock::now();

    // --- Dispatcher Thread: stream from disk, distribute to per-robot feed queues ---
    std::atomic<size_t> total_dispatched{0};
    std::thread dispatcher([&]() {
        reader.iterate([&](const multi_slam::SensorMessage& msg) -> bool {
            auto it = feed_queues.find(msg.robot);
            if (it != feed_queues.end()) {
                it->second->push(msg);   // blocks if queue full (back-pressure)
                total_dispatched.fetch_add(1, std::memory_order_relaxed);
            }
            return true;
        });
        // Signal all feed queues done
        for (auto& [_, fq] : feed_queues)
            fq->signal_done();
        std::cout << "[multi_slam_bench] Dispatcher finished: "
                  << total_dispatched.load() << " messages across "
                  << feed_queues.size() << " robots\n";
    });

    // --- Writer Threads (one per robot) ---
    std::vector<std::thread> writer_threads;
    for (const auto& robot : cfg.robots) {
        writer_threads.emplace_back([&runner, &feed_queues, &read_queues,
                                     robot_name = robot, playback_speed]() {
            auto& fq = feed_queues.at(robot_name);
            auto& rq = read_queues.at(robot_name);
            uint64_t last_ts = 0;

            multi_slam::SensorMessage msg;
            while (fq->pop(msg)) {
                // Simulate physical sensor timing (skip when unthrottled)
                if (playback_speed > 0.0 && last_ts > 0 && msg.timestamp_ns > last_ts) {
                    uint64_t dt_ns = msg.timestamp_ns - last_ts;
                    if (dt_ns > 500'000'000ULL) dt_ns = 500'000'000ULL;
                    dt_ns = static_cast<uint64_t>(static_cast<double>(dt_ns) / playback_speed);
                    std::this_thread::sleep_for(std::chrono::nanoseconds(dt_ns));
                }
                last_ts = msg.timestamp_ns;

                runner.write_to_backend(msg);

                // Hand message to reader thread
                rq->push(std::move(msg));
            }
            rq->signal_done();
        });
    }

    // --- Reader Threads (one per robot) ---
    std::atomic<size_t> total_processed{0};
    std::vector<std::thread> reader_threads;
    for (const auto& robot : cfg.robots) {
        reader_threads.emplace_back([&runner, &read_queues, &total_processed,
                                     robot_name = robot]() {
            auto& rq = read_queues.at(robot_name);
            multi_slam::SensorMessage msg;
            while (rq->pop(msg)) {
                runner.feed_sensor_only(msg);
                total_processed.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    // --- Backend Merge Thread (periodic heavy range_query) ---
    std::thread merge_thread([&runner, &cfg, &merge_stop, &all_writers_done,
                              merge_threads]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        while (!merge_stop.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(static_cast<int>(cfg.merge_interval_sec * 100)));

            uint64_t ts = runner.latest_timestamp();
            if (ts > 0) {
                if (merge_threads <= 1) {
                    runner.trigger_merge_if_due(ts);
                } else {
                    // Correct stress model: ONE real merge + (N-1) concurrent
                    // random range_query reads simulating other robots fetching
                    // map history.  Do NOT duplicate the CPU-heavy ICP.
                    auto merge_pair = runner.check_and_consume_merge(ts);
                    if (merge_pair.has_value()) {
                        auto& [robot_a, robot_b] = *merge_pair;
                        std::atomic<bool> merge_done{false};

                        // Spawn (N-1) background stress-read threads
                        std::vector<std::thread> stress_threads;
                        stress_threads.reserve(merge_threads - 1);
                        for (int i = 0; i < merge_threads - 1; ++i) {
                            stress_threads.emplace_back(
                                [&runner, ts, &merge_done]() {
                                    while (!merge_done.load(std::memory_order_acquire)) {
                                        runner.perform_stress_read(ts);
                                    }
                                });
                        }

                        // Single merge thread does the real ICP-based merge
                        runner.execute_map_merge(robot_a, robot_b, ts);
                        merge_done.store(true, std::memory_order_release);

                        for (auto& t : stress_threads) t.join();
                    }
                }
            }

            if (all_writers_done.load(std::memory_order_acquire))
                break;
        }
    });

    // Wait for dispatcher to finish reading from disk
    dispatcher.join();

    // Wait for all writers to finish
    for (auto& t : writer_threads) t.join();
    all_writers_done.store(true, std::memory_order_release);

    // Wait for all readers to drain their queues
    for (auto& t : reader_threads) t.join();

    // Stop the merge thread
    merge_stop.store(true, std::memory_order_release);
    merge_thread.join();

    auto wall_end = std::chrono::steady_clock::now();
    double wall_sec = std::chrono::duration<double>(wall_end - wall_start).count();

    std::cout << "\n[multi_slam_bench] Finished: " << total_processed.load()
              << " messages in " << wall_sec << " s\n";

    metrics = runner.export_metrics();
    metrics.end_to_end_sec = wall_sec;
    // Label the exec_mode to distinguish stress runs in CSV output
    if (playback_speed == 0.0 || merge_threads > 1)
        metrics.exec_mode = "concurrent_stress";
    else
        metrics.exec_mode = "concurrent";
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    std::string dataset  = get_arg(argc, argv, "--dataset");
    std::string dbpath   = get_arg(argc, argv, "--dbpath");
    std::string output   = get_arg(argc, argv, "--output");
    std::string backend  = get_arg(argc, argv, "--backend", "memory");
    std::string sequence = get_arg(argc, argv, "--sequence", "unknown");
    std::string merge_iv = get_arg(argc, argv, "--merge-interval", "30");
    std::string merge_h  = get_arg(argc, argv, "--merge-history", "50");
    std::string mode     = get_arg(argc, argv, "--mode", "serial");
    std::string pb_speed = get_arg(argc, argv, "--playback_speed", "1.0");
    std::string mg_thr   = get_arg(argc, argv, "--merge_threads", "1");

    if (dataset.empty() || output.empty()) {
        std::cerr << "Usage: multi_slam_bench --dataset <converted_dir> --output <dir>\n"
                  << "       --dbpath <dir>\n"
                  << "       [--backend memory|rtlex|rocksdb|mcap|rosbag|rosfs]\n"
                  << "       [--sequence <name>]\n"
                  << "       [--merge-interval <sec>] [--merge-history <N>]\n"
                  << "       [--mode serial|concurrent]\n"
                  << "       [--playback_speed <double>]  (0.0 = unthrottled)\n"
                  << "       [--merge_threads <int>]      (concurrent merge readers)\n";
        return 1;
    }

    if (mode != "serial" && mode != "concurrent") {
        std::cerr << "[!] Invalid mode: " << mode << " (expected serial or concurrent)\n";
        return 1;
    }

    multi_slam::Config cfg;
    cfg.dataset_dir       = dataset;
    cfg.db_path           = dbpath.empty() ? (output + "/db_temp") : dbpath;
    cfg.output_dir        = output;
    cfg.backend           = backend;
    cfg.exec_mode         = mode;
    cfg.sequence_name     = sequence;
    cfg.merge_interval_sec = std::stod(merge_iv);
    cfg.merge_history_scans = static_cast<size_t>(std::stoul(merge_h));
    cfg.playback_speed      = std::stod(pb_speed);
    cfg.merge_threads       = std::stoi(mg_thr);
    cfg.export_merged_map = true;

    std::filesystem::create_directories(cfg.output_dir);
    std::filesystem::create_directories(cfg.db_path);

    // --- Initialize runner ---
    multi_slam::KimeraMultiRunner runner;
    g_runner_ptr = &runner;
    g_config_ptr = &cfg;
    std::signal(SIGTERM, signal_handler);
    std::signal(SIGINT, signal_handler);
    std::cout << "[multi_slam_bench] Initializing " << runner.name()
              << " (backend=" << backend << ", mode=" << mode
              << ", playback_speed=" << cfg.playback_speed
              << ", merge_threads=" << cfg.merge_threads << ") ...\n";

    try {
        runner.initialize(cfg);
    } catch (const std::exception& e) {
        std::cerr << "[!] Init failed: " << e.what() << "\n";
        return 1;
    }

    // --- Read dataset ---
    multi_slam::S3eReader reader(cfg.dataset_dir);
    auto counts = reader.topic_counts();
    size_t total_expected = 0;
    for (auto& [topic, cnt] : counts) {
        std::cout << "  " << topic << ": " << cnt << " messages\n";
        total_expected += cnt;
    }
    std::cout << "[multi_slam_bench] Total messages in dataset: " << total_expected << "\n";

    multi_slam::MultiSlamMetrics metrics;
    std::string run_status = "Success";
    try {
        if (mode == "concurrent") {
            run_concurrent(runner, reader, metrics, cfg);
        } else {
            run_serial(runner, reader, metrics, total_expected);
        }
    } catch (const std::exception& e) {
        std::cerr << "[!] Run crashed: " << e.what() << "\n";
        run_status = "Crash";
        try {
            metrics = runner.export_metrics();
        } catch (...) {}
    } catch (...) {
        std::cerr << "[!] Run crashed with unknown exception\n";
        run_status = "Crash";
        try {
            metrics = runner.export_metrics();
        } catch (...) {}
    }
    metrics.status = run_status;

    std::cout << "[multi_slam_bench] === Results ===\n"
              << "  Exec Mode              : " << metrics.exec_mode << "\n"
              << "  Status                 : " << metrics.status << "\n"
              << "  End-to-End Time (s)    : " << metrics.end_to_end_sec << "\n"
              << "  Peak RAM (MB)          : " << metrics.peak_ram_mb << "\n"
              << "  Total Merges           : " << metrics.total_merges << "\n"
              << "  Avg Sync Latency (ms)  : " << metrics.avg_sync_latency_ms << "\n"
              << "  Normal FPS             : " << metrics.normal_fps << "\n"
              << "  Merge FPS              : " << metrics.merge_fps << "\n"
              << "  Throughput Drop (%)    : " << metrics.throughput_drop_pct << "\n"
              << "  P99 Write Latency (us) : " << metrics.p99_write_latency_us << "\n"
              << "  Max Write Latency (us) : " << metrics.max_write_latency_us << "\n"
              << "  Avg Read Latency (us)  : " << metrics.avg_read_latency_us << "\n"
              << "  P99 Read Latency (us)  : " << metrics.p99_read_latency_us << "\n"
              << "  Total Queries          : " << metrics.total_queries << "\n"
              << "  Avg Query Latency (us) : " << metrics.avg_query_latency_us << "\n"
              << "  P99 Query Latency (us) : " << metrics.p99_query_latency_us << "\n";

    // Per-robot memory
    for (auto& [robot, ram] : metrics.per_robot_ram_mb) {
        std::cout << "  " << robot << " Peak RAM (MB) : " << ram << "\n";
    }

    // Write the summary CSV BEFORE the expensive map export so the
    // automation script can parse results even if the PLY write is slow.
    multi_slam::MetricLogger summary_logger(cfg.output_dir);
    summary_logger.export_summary_csv(
        cfg.output_dir + "/multi_summary.csv", metrics, backend, sequence);

    runner.shutdown();
    std::cout << "[multi_slam_bench] Done.\n";
    return 0;
}

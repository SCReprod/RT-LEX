// ---------------------------------------------------------------------------
// Algorithmic Benchmark — main entry point.
//
// Usage:
//   algo_benchmark --dataset <dir> --ovconfig <yaml> --dbpath <dir>
//                  --output <dir> [--backend <memory|rtlex|rocksdb|mcap|rosbag|rosfs>]
//                  [--no-intercept] [--mode serial|concurrent]
// ---------------------------------------------------------------------------

#include "core/algorithm_runner.hpp"
#include "core/euroc_reader.hpp"
#include "core/types.hpp"
#include "runners/openvins_runner.hpp"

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

// ---------------------------------------------------------------------------
// Crash data preservation — flush partial metrics on SIGTERM/SIGINT
// ---------------------------------------------------------------------------
static std::atomic<bool> g_interrupted{false};
static algo_bench::OpenVinsRunner* g_runner_ptr = nullptr;
static std::string g_output_dir;

static void signal_handler(int sig) {
    g_interrupted.store(true, std::memory_order_release);
    if (g_runner_ptr) {
        auto metrics = g_runner_ptr->export_metrics();
        double fps = 0.0;
        if (metrics.total_duration_sec > 0)
            fps = static_cast<double>(metrics.total_frames) / metrics.total_duration_sec;
        std::cout << "\n[algo_bench] === Partial Results (signal " << sig << ") ===\n"
                  << "  Status: Crash\n"
                  << "  Total Time (s)         : " << metrics.total_duration_sec << "\n"
                  << "  Frames processed: " << metrics.total_frames << "\n"
                  << "  FPS: " << fps << "\n"
                  << "  P99 write latency: " << metrics.p99_write_latency_us << "\n"
                  << "  Avg read latency: " << metrics.avg_read_latency_us << "\n"
                  << "  P99 read latency: " << metrics.p99_read_latency_us << "\n"
                  << "  Engine RAM (MB): " << metrics.engine_ram_mb << "\n"
                  << std::flush;
    }
    std::_Exit(128 + sig);
}

static std::string get_arg(int argc, char** argv, const std::string& flag, const std::string& def = "") {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == flag) return argv[i + 1];
    }
    return def;
}

static bool has_flag(int argc, char** argv, const std::string& flag) {
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == flag) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Serial execution — original behaviour
// ---------------------------------------------------------------------------
static void run_serial(algo_bench::OpenVinsRunner& runner,
                       algo_bench::EurocReader& reader,
                       algo_bench::AlgorithmMetrics& metrics) {
    size_t msg_count = 0;
    auto wall_start = std::chrono::steady_clock::now();

    reader.iterate([&](const algo_bench::SensorMessage& msg) -> bool {
        runner.process_sensor_data(msg);
        ++msg_count;
        if (msg_count % 10000 == 0) {
            std::cout << "  ... processed " << msg_count << " messages\r" << std::flush;
        }
        return true;
    });

    auto wall_end = std::chrono::steady_clock::now();
    double wall_sec = std::chrono::duration<double>(wall_end - wall_start).count();

    std::cout << "\n[algo_bench] Finished: " << msg_count << " messages in " << wall_sec << " s\n";

    metrics = runner.export_metrics();
    metrics.total_duration_sec = wall_sec;
    metrics.exec_mode = "serial";
}

// ---------------------------------------------------------------------------
// Concurrent execution — writer + reader threads
// ---------------------------------------------------------------------------
static void run_concurrent(algo_bench::OpenVinsRunner& runner,
                           algo_bench::EurocReader& reader,
                           algo_bench::AlgorithmMetrics& metrics) {
    // Pre-read all messages into memory so the writer can iterate freely
    std::vector<algo_bench::SensorMessage> all_messages;
    reader.iterate([&](const algo_bench::SensorMessage& msg) -> bool {
        all_messages.push_back(msg);
        return true;
    });
    std::cout << "[algo_bench] Pre-loaded " << all_messages.size()
              << " messages for concurrent mode\n";

    // Shared bounded queue between writer and reader (backpressure)
    std::mutex queue_mu;
    std::condition_variable writer_cv;  // blocks writer when queue full
    std::condition_variable reader_cv;  // blocks reader when queue empty
    std::queue<algo_bench::SensorMessage> ready_queue;
    std::atomic<bool> writer_done{false};
    constexpr size_t kMaxQueueSize = 30;

    auto wall_start = std::chrono::steady_clock::now();

    // Writer thread — writes to backend at maximum unthrottled throughput
    // Backpressure: blocks when queue is full (no frame dropping)
    std::thread writer_thread([&]() {
        for (auto& msg : all_messages) {
            // Measure write latency
            auto t0 = std::chrono::steady_clock::now();
            runner.write_to_backend(msg);
            auto t1 = std::chrono::steady_clock::now();
            double lat_us = std::chrono::duration<double, std::micro>(t1 - t0).count();
            runner.metric_logger().log_write_latency(lat_us);

            // Backpressure: wait until there is space in the queue
            {
                std::unique_lock<std::mutex> lk(queue_mu);
                writer_cv.wait(lk, [&] { return ready_queue.size() < kMaxQueueSize; });
                ready_queue.push(msg);
            }
            reader_cv.notify_one();
        }
        writer_done.store(true, std::memory_order_release);
        reader_cv.notify_all();
    });

    // Reader thread — VIO frontend, blocks when data not yet available
    size_t msg_count = 0;
    while (true) {
        algo_bench::SensorMessage msg;
        {
            std::unique_lock<std::mutex> lk(queue_mu);
            reader_cv.wait(lk, [&] {
                return !ready_queue.empty() || writer_done.load(std::memory_order_acquire);
            });
            if (ready_queue.empty()) break;
            msg = std::move(ready_queue.front());
            ready_queue.pop();
        }
        // Notify writer that a slot freed up
        writer_cv.notify_one();

        runner.feed_sensor_only(msg);
        ++msg_count;
        if (msg_count % 10000 == 0) {
            std::cout << "  ... processed " << msg_count << " messages\r" << std::flush;
        }
    }

    writer_thread.join();

    auto wall_end = std::chrono::steady_clock::now();
    double wall_sec = std::chrono::duration<double>(wall_end - wall_start).count();

    std::cout << "\n[algo_bench] Finished: " << msg_count << " messages in " << wall_sec << " s\n";

    metrics = runner.export_metrics();
    metrics.total_duration_sec = wall_sec;
    metrics.exec_mode = "concurrent";
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    std::string dataset   = get_arg(argc, argv, "--dataset");
    std::string ovconfig  = get_arg(argc, argv, "--ovconfig");
    std::string dbpath    = get_arg(argc, argv, "--dbpath");
    std::string output    = get_arg(argc, argv, "--output");
    std::string backend   = get_arg(argc, argv, "--backend", "memory");
    std::string mode      = get_arg(argc, argv, "--mode", "serial");
    bool no_intercept     = has_flag(argc, argv, "--no-intercept");

    if (dataset.empty() || ovconfig.empty() || output.empty()) {
        std::cerr << "Usage: algo_benchmark --dataset <dir> --ovconfig <yaml>\n"
                  << "       --dbpath <dir> --output <dir>\n"
                  << "       [--backend memory|rtlex|rocksdb|mcap|rosbag|rosfs]\n"
                  << "       [--mode serial|concurrent]\n"
                  << "       [--no-intercept]\n";
        return 1;
    }

    if (mode != "serial" && mode != "concurrent") {
        std::cerr << "[!] Invalid mode: " << mode << " (expected serial or concurrent)\n";
        return 1;
    }

    // Validate config file exists
    if (!std::filesystem::exists(ovconfig)) {
        std::cerr << "[!] OpenVINS config not found: " << ovconfig << "\n";
        return 1;
    }

    algo_bench::Config cfg;
    cfg.dataset_dir           = dataset;
    cfg.openvins_config_yaml  = ovconfig;
    cfg.output_dir            = output;
    cfg.rtlex_db_path         = dbpath.empty() ? (output + "/db_temp") : dbpath;
    cfg.export_trajectory     = true;
    cfg.backend               = backend;
    cfg.exec_mode             = mode;

    // Intercept is enabled for non-memory backends, unless --no-intercept
    cfg.enable_rtlex_intercept = !no_intercept && (backend != "memory");

    std::filesystem::create_directories(cfg.output_dir);

    auto runner = std::make_unique<algo_bench::OpenVinsRunner>();
    g_runner_ptr = runner.get();
    g_output_dir = cfg.output_dir;
    std::signal(SIGTERM, signal_handler);
    std::signal(SIGINT, signal_handler);
    std::cout << "[algo_bench] Initializing " << runner->name()
              << " (backend=" << backend << ", mode=" << mode << ") ...\n";

    try {
        runner->initialize(cfg);
    } catch (const std::exception& e) {
        std::cerr << "[!] Init failed: " << e.what() << "\n";
        return 1;
    }

    algo_bench::EurocReader reader(cfg.dataset_dir);
    std::cout << "[algo_bench] Reading dataset from: " << cfg.dataset_dir << "\n";

    algo_bench::AlgorithmMetrics metrics;
    if (mode == "concurrent") {
        run_concurrent(*runner, reader, metrics);
    } else {
        run_serial(*runner, reader, metrics);
    }

    std::cout << "[algo_bench] === Results ===\n"
              << "  Status: Success\n"
              << "  Exec Mode              : " << metrics.exec_mode << "\n"
              << "  Total Time (s)         : " << metrics.total_duration_sec << "\n"
              << "  Engine RAM (MB)        : " << metrics.engine_ram_mb << "\n"
              << "  Peak RAM (MB)          : " << metrics.peak_ram_mb << "\n"
              << "  Avg read latency: " << metrics.avg_read_latency_us << "\n"
              << "  P99 read latency: " << metrics.p99_read_latency_us << "\n"
              << "  Avg query latency: " << metrics.avg_query_latency_us << "\n"
              << "  P99 query latency: " << metrics.p99_query_latency_us << "\n"
              << "  P99 write latency: " << metrics.p99_write_latency_us << "\n"
              << "  History queries: " << metrics.total_queries << "\n"
              << "  Frames processed: " << metrics.total_frames << "\n"
              << "  Dropped frames         : " << metrics.dropped_frames << "\n";

    runner->shutdown();
    std::cout << "[algo_bench] Done.\n";
    return 0;
}
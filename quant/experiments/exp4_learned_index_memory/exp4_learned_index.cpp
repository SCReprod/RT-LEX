/*
 * Experiment 4: Learned Index Memory Footprint Scaling
 *
 * Purpose: Demonstrate that in-memory learned indexes (PGM-Index, ALEX, LIPP)
 * have memory footprints that scale linearly or super-linearly with data size,
 * making them infeasible on edge devices for large-scale time-series data.
 *
 * Baselines: PGM-Index, ALEX, LIPP
 * Metric: Total memory footprint (index + key storage) at various data sizes
 *
 * Usage: ./exp4_learned_index <output_csv> <bench_bin_dir1> [bench_bin_dir2 ...]
 */

#include "bench_bin_reader.hpp"

#include <pgm/pgm_index.hpp>
#include <core/alex.h>
#include <core/lipp.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <malloc.h>
#include <numeric>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// ======================== Memory Tracking ========================

// Use malloc_info / mallinfo2 for heap tracking
static size_t get_heap_used() {
    struct mallinfo2 mi = mallinfo2();
    return mi.uordblks; // total allocated space
}

// Wrapper to measure delta heap usage of a function
template <typename Func>
static size_t measure_heap_delta(Func&& f) {
    malloc_trim(0);
    size_t before = get_heap_used();
    f();
    size_t after = get_heap_used();
    return after > before ? after - before : 0;
}

// ======================== PGM-Index Test ========================

struct IndexResult {
    std::string index_name;
    uint64_t num_keys;
    uint64_t index_memory_bytes;    // Index structure only
    uint64_t key_array_bytes;       // Keys stored (for PGM, the sorted array)
    uint64_t total_memory_bytes;    // index + keys
    double bytes_per_key;
    double build_time_sec;
    double lookup_time_ns_per_key;  // Average point query time
};

IndexResult run_pgm_test(const std::vector<uint64_t>& keys, uint64_t n) {
    IndexResult result{};
    result.index_name = "PGM-Index";
    result.num_keys = n;

    // PGM requires sorted keys (our timestamps are already monotonically increasing)
    std::vector<uint64_t> sorted_keys(keys.begin(), keys.begin() + n);

    result.key_array_bytes = n * sizeof(uint64_t);

    // Build PGM index
    size_t idx_mem = 0;
    pgm::PGMIndex<uint64_t, 64>* pgm_idx = nullptr;

    auto t0 = std::chrono::steady_clock::now();
    idx_mem = measure_heap_delta([&]() {
        pgm_idx = new pgm::PGMIndex<uint64_t, 64>(sorted_keys.begin(), sorted_keys.end());
    });
    auto t1 = std::chrono::steady_clock::now();

    result.build_time_sec = std::chrono::duration<double>(t1 - t0).count();
    result.index_memory_bytes = pgm_idx->size_in_bytes();
    result.total_memory_bytes = result.index_memory_bytes + result.key_array_bytes;
    result.bytes_per_key = static_cast<double>(result.total_memory_bytes) / n;

    // Benchmark lookups
    const uint64_t lookup_count = std::min((uint64_t)100000, n);
    auto t2 = std::chrono::steady_clock::now();
    size_t sink = 0;
    for (uint64_t i = 0; i < lookup_count; ++i) {
        uint64_t key = sorted_keys[i * (n / lookup_count)];
        auto range = pgm_idx->search(key);
        sink += range.lo;
    }
    auto t3 = std::chrono::steady_clock::now();
    result.lookup_time_ns_per_key =
        std::chrono::duration<double, std::nano>(t3 - t2).count() / lookup_count;
    (void)sink;

    delete pgm_idx;
    return result;
}

// ======================== ALEX Test ========================

IndexResult run_alex_test(const std::vector<uint64_t>& keys, uint64_t n) {
    IndexResult result{};
    result.index_name = "ALEX";
    result.num_keys = n;

    alex::Alex<uint64_t, uint64_t> alex_idx;

    auto t0 = std::chrono::steady_clock::now();
    size_t mem_delta = measure_heap_delta([&]() {
        // ALEX supports dynamic insertion
        for (uint64_t i = 0; i < n; ++i) {
            alex_idx.insert(keys[i], i); // key=timestamp, value=position
        }
    });
    auto t1 = std::chrono::steady_clock::now();

    result.build_time_sec = std::chrono::duration<double>(t1 - t0).count();

    // ALEX stores keys internally - model_size + data_size
    result.index_memory_bytes = alex_idx.model_size();
    result.key_array_bytes = alex_idx.data_size();
    result.total_memory_bytes = result.index_memory_bytes + result.key_array_bytes;
    result.bytes_per_key = static_cast<double>(result.total_memory_bytes) / n;

    // Benchmark lookups
    const uint64_t lookup_count = std::min((uint64_t)100000, n);
    auto t2 = std::chrono::steady_clock::now();
    uint64_t sink = 0;
    for (uint64_t i = 0; i < lookup_count; ++i) {
        uint64_t key = keys[i * (n / lookup_count)];
        auto it = alex_idx.find(key);
        if (it != alex_idx.end()) sink += it.payload();
    }
    auto t3 = std::chrono::steady_clock::now();
    result.lookup_time_ns_per_key =
        std::chrono::duration<double, std::nano>(t3 - t2).count() / lookup_count;
    (void)sink;

    return result;
}

// ======================== LIPP Test ========================

IndexResult run_lipp_test(const std::vector<uint64_t>& keys, uint64_t n) {
    IndexResult result{};
    result.index_name = "LIPP";
    result.num_keys = n;

    LIPP<uint64_t, uint64_t> lipp_idx;

    auto t0 = std::chrono::steady_clock::now();
    size_t mem_delta = measure_heap_delta([&]() {
        for (uint64_t i = 0; i < n; ++i) {
            lipp_idx.insert(keys[i], i);
        }
    });
    auto t1 = std::chrono::steady_clock::now();

    result.build_time_sec = std::chrono::duration<double>(t1 - t0).count();

    // LIPP tracks its own memory usage via index_size()
    result.total_memory_bytes = lipp_idx.index_size(true, false);
    result.index_memory_bytes = result.total_memory_bytes;
    result.key_array_bytes = 0; // keys are embedded in tree nodes
    result.bytes_per_key = static_cast<double>(result.total_memory_bytes) / n;

    // Benchmark lookups
    const uint64_t lookup_count = std::min((uint64_t)100000, n);
    auto t2 = std::chrono::steady_clock::now();
    uint64_t sink = 0;
    for (uint64_t i = 0; i < lookup_count; ++i) {
        uint64_t key = keys[i * (n / lookup_count)];
        if (lipp_idx.exists(key)) {
            sink += lipp_idx.at(key);
        }
    }
    auto t3 = std::chrono::steady_clock::now();
    result.lookup_time_ns_per_key =
        std::chrono::duration<double, std::nano>(t3 - t2).count() / lookup_count;
    (void)sink;

    return result;
}

// ======================== Main ========================

void print_usage(const char* prog) {
    std::cerr << "Usage: " << prog
              << " <output_csv> <bench_bin_dir1> [bench_bin_dir2 ...]\n";
}

int main(int argc, char* argv[]) {
    if (argc < 3) {
        print_usage(argv[0]);
        return 1;
    }

    std::string output_csv = argv[1];
    std::vector<std::string> bench_dirs;
    for (int i = 2; i < argc; ++i) {
        bench_dirs.push_back(argv[i]);
    }

    // Concatenate timestamps from high-frequency IMU topic
    const std::string topic_file = "dvs_imu.bin";
    auto all_timestamps = quant::concatenate_timestamps(bench_dirs, topic_file, 1000000);
    if (all_timestamps.empty()) {
        std::cerr << "No timestamps found\n";
        return 1;
    }

    std::cout << "Total available timestamps: " << all_timestamps.size() << "\n";

    // Test scales: 1M, 5M, 10M, 50M, 100M
    // If we don't have enough real data, duplicate with offset
    std::vector<uint64_t> scale_points = {
        1000000, 5000000, 10000000, 50000000, 100000000
    };

    // Extend timestamps if needed by repeating with offset
    std::vector<uint64_t> extended = all_timestamps;
    uint64_t max_needed = scale_points.back();
    while (extended.size() < max_needed) {
        uint64_t offset = extended.back() + 1000000; // 1ms gap
        size_t orig_size = all_timestamps.size();
        for (size_t i = 0; i < orig_size && extended.size() < max_needed; ++i) {
            extended.push_back(offset + (all_timestamps[i] - all_timestamps[0]));
        }
    }

    std::cout << "Extended to " << extended.size() << " timestamps\n";

    std::ofstream csv(output_csv);
    csv << "index_name,num_keys,index_memory_bytes,key_array_bytes,"
        << "total_memory_bytes,bytes_per_key,build_time_sec,"
        << "lookup_time_ns_per_key\n";

    for (uint64_t n : scale_points) {
        if (n > extended.size()) {
            std::cerr << "Not enough data for " << n << " keys, skipping\n";
            continue;
        }

        std::cout << "\n=== Scale: " << n / 1000000 << "M keys ===\n";

        // PGM-Index
        {
            std::cout << "  Running PGM-Index... " << std::flush;
            auto r = run_pgm_test(extended, n);
            std::cout << "total=" << r.total_memory_bytes / (1024*1024) << "MB "
                      << "(" << r.bytes_per_key << " B/key)\n";
            csv << r.index_name << "," << r.num_keys << ","
                << r.index_memory_bytes << "," << r.key_array_bytes << ","
                << r.total_memory_bytes << "," << r.bytes_per_key << ","
                << r.build_time_sec << "," << r.lookup_time_ns_per_key << "\n";
        }

        // ALEX
        {
            std::cout << "  Running ALEX... " << std::flush;
            auto r = run_alex_test(extended, n);
            std::cout << "total=" << r.total_memory_bytes / (1024*1024) << "MB "
                      << "(" << r.bytes_per_key << " B/key)\n";
            csv << r.index_name << "," << r.num_keys << ","
                << r.index_memory_bytes << "," << r.key_array_bytes << ","
                << r.total_memory_bytes << "," << r.bytes_per_key << ","
                << r.build_time_sec << "," << r.lookup_time_ns_per_key << "\n";
        }

        // LIPP
        {
            std::cout << "  Running LIPP... " << std::flush;
            auto r = run_lipp_test(extended, n);
            std::cout << "total=" << r.total_memory_bytes / (1024*1024) << "MB "
                      << "(" << r.bytes_per_key << " B/key)\n";
            csv << r.index_name << "," << r.num_keys << ","
                << r.index_memory_bytes << "," << r.key_array_bytes << ","
                << r.total_memory_bytes << "," << r.bytes_per_key << ","
                << r.build_time_sec << "," << r.lookup_time_ns_per_key << "\n";
        }

        csv.flush();
    }

    csv.close();
    std::cout << "\nResults written to: " << output_csv << "\n";
    return 0;
}

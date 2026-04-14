#include "bench_bin_reader.hpp"
#include <rocksdb/db.h>
#include <rocksdb/options.h>
#include <rocksdb/write_batch.h>
#include <rocksdb/statistics.h>
#include <rocksdb/table.h>
#include <rocksdb/cache.h> // 必须包含此头文件以设置 Cache

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <numeric>
#include <random>
#include <thread>
#include <vector>
#include <unistd.h>

namespace fs = std::filesystem;

// 获取当前进程的 RSS 内存占用
static uint64_t get_rss_bytes() {
    std::ifstream f("/proc/self/statm");
    uint64_t pages, resident;
    if (f >> pages >> resident) {
        return resident * sysconf(_SC_PAGESIZE);
    }
    return 0;
}

// 延迟统计结构
struct LatencyStats {
    double p50_us, p95_us, p99_us, max_us, avg_us;
};

LatencyStats compute_latency_stats(std::vector<double>& latencies_us) {
    if (latencies_us.empty()) return {0,0,0,0,0};
    std::sort(latencies_us.begin(), latencies_us.end());
    size_t n = latencies_us.size();
    double sum = std::accumulate(latencies_us.begin(), latencies_us.end(), 0.0);
    return {latencies_us[n/2], latencies_us[n*0.95], latencies_us[n*0.99], latencies_us.back(), sum / n};
}

// 实验结果存储
struct ExpResult {
    std::string config_name;
    uint64_t write_buffer_size_mb;
    uint64_t max_write_buffer_number;
    uint64_t num_keys;
    double total_elapsed_sec;
    double throughput_kops;
    LatencyStats write_lat;
    LatencyStats read_lat;
    uint64_t peak_rss_bytes, baseline_rss_bytes, final_db_size_bytes, raw_data_bytes;
    double write_amplification;
    uint64_t stall_time_ms;
};

ExpResult run_rocksdb_config(const std::vector<uint64_t>& timestamps,
                             const std::string& db_path,
                             uint32_t payload_size_small,
                             uint32_t payload_size_large,
                             uint64_t write_buffer_size,
                             uint64_t max_write_buffer_number,
                             const std::string& config_name) {
    ExpResult result{};
    result.config_name = config_name;
    result.write_buffer_size_mb = write_buffer_size / (1024 * 1024);
    result.max_write_buffer_number = max_write_buffer_number;
    result.num_keys = timestamps.size();
    
    fs::remove_all(db_path);
    fs::create_directories(fs::path(db_path).parent_path());

    rocksdb::Options options;
    options.create_if_missing = true;
    options.write_buffer_size = write_buffer_size;
    options.max_write_buffer_number = max_write_buffer_number;
    options.compression = rocksdb::kNoCompression; // 明确关闭压缩以配合随机数据测试
    
    // 限制后台资源以模拟低功耗边缘硬件
    options.max_background_compactions = 2;
    options.max_background_flushes = 1;
    options.statistics = rocksdb::CreateDBStatistics();

    // 限制 Block Cache 为 64MB，防止系统 Cache 干扰读取延迟
    rocksdb::BlockBasedTableOptions table_options;
    table_options.block_cache = rocksdb::NewLRUCache(64 * 1024 * 1024);
    options.table_factory.reset(rocksdb::NewBlockBasedTableFactory(table_options));

    rocksdb::DB* db = nullptr;
    auto s = rocksdb::DB::Open(options, db_path, &db);
    
    // 【修复关键点：随机化 Payload 以击穿压缩算法】
    std::mt19937 rng_gen(42);
    std::uniform_int_distribution<uint8_t> dist_byte(0, 255);
    auto make_random_payload = [&](size_t sz) {
        std::vector<uint8_t> p(sz);
        for(auto& b : p) b = dist_byte(rng_gen);
        return p;
    };
    std::vector<uint8_t> payload_small = make_random_payload(payload_size_small);
    std::vector<uint8_t> payload_large = make_random_payload(payload_size_large);

    std::vector<double> w_lats, r_lats;
    w_lats.reserve(timestamps.size());
    r_lats.reserve(20000); 

    std::atomic<bool> write_done{false};
    std::atomic<uint64_t> current_w_idx{0};
    std::mutex r_lat_mtx;

    // 并行读取线程
    std::thread reader([&]() {
        std::mt19937 r_rng(1337);
        rocksdb::ReadOptions ro;
        std::string val;
        while (!write_done.load()) {
            uint64_t max_idx = current_w_idx.load();
            if (max_idx < 100) { std::this_thread::yield(); continue; }
            
            std::uniform_int_distribution<uint64_t> d(0, max_idx - 1);
            uint64_t ts_be = __builtin_bswap64(timestamps[d(r_rng)]);
            rocksdb::Slice key(reinterpret_cast<const char*>(&ts_be), sizeof(ts_be));

            auto t0 = std::chrono::steady_clock::now();
            db->Get(ro, key, &val);
            auto t1 = std::chrono::steady_clock::now();
            
            double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
            { std::lock_guard<std::mutex> lk(r_lat_mtx); r_lats.push_back(us); }
            std::this_thread::sleep_for(std::chrono::milliseconds(1)); // 模拟机器人实际查询频率
        }
    });

    result.baseline_rss_bytes = get_rss_bytes();
    uint64_t peak_rss = result.baseline_rss_bytes;
    auto t_start = std::chrono::steady_clock::now();
    uint64_t total_written = 0;

    // 写入循环
    for (size_t i = 0; i < timestamps.size(); ++i) {
        uint64_t ts_be = __builtin_bswap64(timestamps[i]);
        rocksdb::Slice key(reinterpret_cast<const char*>(&ts_be), sizeof(ts_be));
        rocksdb::Slice val = (i % 100 == 0) ? 
            rocksdb::Slice((char*)payload_large.data(), payload_large.size()) :
            rocksdb::Slice((char*)payload_small.data(), payload_small.size());

        auto t0 = std::chrono::steady_clock::now();
        db->Put(rocksdb::WriteOptions(), key, val);
        auto t1 = std::chrono::steady_clock::now();

        w_lats.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        total_written += (key.size() + val.size());
        current_w_idx.store(i);

        if (i % 5000 == 0) peak_rss = std::max(peak_rss, get_rss_bytes());
    }

    write_done.store(true);
    reader.join();
    auto t_end = std::chrono::steady_clock::now();

    // 统计计算
    result.total_elapsed_sec = std::chrono::duration<double>(t_end - t_start).count();
    result.throughput_kops = timestamps.size() / result.total_elapsed_sec / 1000.0;
    result.peak_rss_bytes = peak_rss;
    result.write_lat = compute_latency_stats(w_lats);
    result.read_lat = compute_latency_stats(r_lats);
    result.raw_data_bytes = total_written;
    result.stall_time_ms = options.statistics->getTickerCount(rocksdb::STALL_MICROS) / 1000;
    
    uint64_t disk_write = options.statistics->getTickerCount(rocksdb::FLUSH_WRITE_BYTES) + 
                          options.statistics->getTickerCount(rocksdb::COMPACT_WRITE_BYTES);
    result.write_amplification = (double)disk_write / total_written;

    // 计算实际 DB 大小
    uint64_t db_size = 0;
    for (const auto& e : fs::recursive_directory_iterator(db_path)) if (e.is_regular_file()) db_size += e.file_size();
    result.final_db_size_bytes = db_size;

    delete db;
    return result;
}

void print_usage(const char* prog) {
    std::cerr << "Usage: " << prog << " <output_csv> <bench_bin_dir1> [bench_bin_dir2 ...]\n";
}

int main(int argc, char* argv[]) {
    if (argc < 3) {
        print_usage(argv[0]);
        return 1;
    }

    std::string output_csv = argv[1];
    std::vector<std::string> bench_dirs;
    for (int i = 2; i < argc; ++i) bench_dirs.push_back(argv[i]);

    const std::string topic_file = "dvs_imu.bin";
    auto timestamps = quant::concatenate_timestamps(bench_dirs, topic_file, 1000000);
    if (timestamps.empty()) return 1;
    
    std::cout << "Total concatenated timestamps: " << timestamps.size() << "\n";

    // MODIFIED: Define heterogeneous payloads
    const uint32_t payload_size_small = 321;       // IMU Data
    const uint32_t payload_size_large = 64 * 1024; // 64KB Vision/Pointcloud feature
    const std::string tmp_dir = "/tmp/quant_exp2";

    struct Config {
        uint64_t write_buffer_size;
        uint64_t max_write_buffer_number;
        std::string name;
    };

    // MODIFIED: Kept max_write_buffer_number strictly constant (at 4) to control variables.
    // The only independent variable now is write_buffer_size.
    std::vector<Config> configs = {
        {4   * 1024 * 1024, 4, "tiny_4MB"},
        {16  * 1024 * 1024, 4, "small_16MB"},
        {64  * 1024 * 1024, 4, "medium_64MB"},
        {128 * 1024 * 1024, 4, "large_128MB"},
        {256 * 1024 * 1024, 4, "xlarge_256MB"}
    };

    std::ofstream csv(output_csv);
    csv << "config_name,write_buffer_size_mb,max_write_buffer_number,num_keys,"
        << "raw_data_bytes,total_elapsed_sec,throughput_kops,"
        << "avg_latency_us,p50_latency_us,p95_latency_us,p99_latency_us,"
        << "max_latency_us,read_p99_us,baseline_rss_bytes,peak_rss_bytes,"
        << "delta_rss_bytes,final_db_size_bytes,write_amplification,stall_time_ms\n";

    for (const auto& cfg : configs) {
        std::cout << "\n=== Config: " << cfg.name << " (WBS="
                  << cfg.write_buffer_size / (1024*1024) << "MB) ===\n";

        std::string db_path = tmp_dir + "/rocksdb_" + cfg.name;
        // 调用逻辑
        auto r = run_rocksdb_config(timestamps, db_path, payload_size_small, payload_size_large,
                                    cfg.write_buffer_size, cfg.max_write_buffer_number, cfg.name);

        // 修复点 1: 标准输出打印使用 r.write_lat
        std::cout << "  Throughput: " << r.throughput_kops << " Kops/s\n"
                  << "  P99 Write Latency: " << r.write_lat.p99_us << " us\n" // 关键修改
                  << "  Write Stalls (Engine blocked): " << r.stall_time_ms << " ms\n"
                  << "  Peak RSS delta: " << (r.peak_rss_bytes - r.baseline_rss_bytes) / (1024*1024) << " MB\n"
                  << "  Write Amplification: " << r.write_amplification << "\n";

        // 修复点 2: CSV 写入使用正确的成员名
        csv << cfg.name << "," << r.write_buffer_size_mb << "," << r.max_write_buffer_number << ","
            << r.num_keys << "," << r.raw_data_bytes << "," << r.total_elapsed_sec << ","
            << r.throughput_kops << "," 
            << r.write_lat.avg_us << "," 
            << r.write_lat.p50_us << ","
            << r.write_lat.p95_us << "," 
            << r.write_lat.p99_us << "," 
            << r.write_lat.max_us << ","
            << r.read_lat.p99_us << "," // 修改为 r.read_lat
            << r.baseline_rss_bytes << "," << r.peak_rss_bytes << ","
            << (r.peak_rss_bytes - r.baseline_rss_bytes) << "," << r.final_db_size_bytes << ","
            << r.write_amplification << "," << r.stall_time_ms << "\n";
    }

    csv.close();
    std::cout << "\nResults written to: " << output_csv << "\n";
    return 0;
}
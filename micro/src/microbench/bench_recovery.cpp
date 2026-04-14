#include "engine/engine_factory.hpp"
#include "dataset/stream_reader.hpp"
#include <iostream>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <vector>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace rtlex_bench;

struct TempDirCleaner {
    std::string path;
    TempDirCleaner(std::string p) : path(p) { fs::remove_all(path); fs::create_directories(path); }
    ~TempDirCleaner() { std::error_code ec; fs::remove_all(path, ec); }
};

// 模拟 RT-LEX 崩溃：删除 .model（模型丢失），截断 .pck（模拟写入中断）
// 保留 .pck/.ptr 文件本身，因为 recover_from_file() 需要扫描其中的有效页
void simulate_crash_rtlex(const std::string& path) {
    for (const auto& entry : fs::recursive_directory_iterator(path)) {
        std::string fname = entry.path().filename().string();
        if (fname == ".model") {
            // 模型文件完全丢失
            fs::remove(entry.path());
        } else if (fname == ".pck") {
            // 截断 .pck 最后 ~10%，模拟崩溃时未写完的尾部页
            auto fsize = fs::file_size(entry.path());
            if (fsize > 0) {
                fs::resize_file(entry.path(), fsize * 9 / 10);
            }
        }
        // .ptr 和 .scd 保留完整
    }
}

int main(int argc, char** argv) {
    if (argc < 2) return 1;
    std::string dataset_path = argv[1];

    std::string output_dir = "output/results";
    fs::create_directories(output_dir);
    std::string csv_path = output_dir + "/bench_recovery.csv";
    bool need_header = !fs::exists(csv_path) || fs::file_size(csv_path) == 0;
    std::ofstream csv(csv_path, std::ios::app);
    if (need_header) csv << "Engine,Recovery_Time_ms\n";

    std::string real_topic;
    ConvertedDataReader init_reader(dataset_path);
    init_reader.iterate([&](const Message& msg) -> bool { real_topic = msg.topic; return false; });

    std::vector<std::string> engines = {"rtlex", "rocksdb", "rosbag", "mcap", "rosfs"};

    for (const auto& engine_name : engines) {
        std::string path = "output/bench_tmp_recovery_" + engine_name;
        TempDirCleaner cleaner(path);

        std::cout << "\n============================================\n";
        std::cout << "Testing Crash Recovery for Engine: [" << engine_name << "]\n";
        std::cout << "============================================\n";

        std::cout << "[1/3] Loading real dataset...\n";
        try {
            auto engine = EngineFactory::create(engine_name);
            engine->init(path, EngineMode::Write);
            ConvertedDataReader reader(dataset_path);
            reader.iterate([&](const Message& msg) -> bool {
                engine->write(msg);
                return true;
            });
            engine->close();
            if (engine_name == "rtlex") {
                simulate_crash_rtlex(path);
            }
        } catch (const std::exception& e) {
            std::cout << ">>> FAILED: " << engine_name << " crashed during DATA LOAD: " << e.what() << "\n";
            csv << engine_name << ",-1.000\n";
            continue; 
        }

        std::cout << "[2/3] Attempting auto-recovery...\n";
        double recovery_time_ms = -1.0;

        auto start = std::chrono::high_resolution_clock::now();
        try {
            auto engine_rec = EngineFactory::create(engine_name);
            engine_rec->init(path, EngineMode::Read); 
            
            auto result = engine_rec->range_query(real_topic, 0, UINT64_MAX);
            if (result == 0) { 
                throw std::runtime_error("File corrupted, 0 messages recovered.");
            }

            auto end = std::chrono::high_resolution_clock::now();
            
            // [精度修复] 使用微秒计算，转为双精度浮点毫秒
            auto recovery_time_us = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();
            recovery_time_ms = recovery_time_us / 1000.0;
            
            std::cout << ">>> SUCCESS: " << engine_name << " Recovery Time: " 
                      << std::fixed << std::setprecision(3) << recovery_time_ms 
                      << " ms (" << recovery_time_us << " us) <<<\n";
                      
        } catch (const std::exception& e) {
            std::cout << ">>> FAILED: " << engine_name << " threw an exception during recovery: " << e.what() << " <<<\n";
        } catch (...) {
            std::cout << ">>> FAILED: " << engine_name << " crashed completely <<<\n";
        }

        csv << engine_name << "," << std::fixed << std::setprecision(3) << recovery_time_ms << "\n";
        csv.flush();
    }
    return 0;
}
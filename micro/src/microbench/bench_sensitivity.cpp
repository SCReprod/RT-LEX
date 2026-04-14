#include "engine/engine_factory.hpp"
#include "dataset/stream_reader.hpp"
#include <iostream>
#include <chrono>
#include <filesystem>
#include <vector>
#include <random>
#include <fstream>
#include <iomanip>

namespace fs = std::filesystem;
using namespace rtlex_bench;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: " << argv[0] << " <real_dataset_path>\n";
        return 1;
    }
    std::string dataset_path = argv[1];
    const std::string path = "/tmp/bench_sensitivity_rtlex";
    
    std::vector<std::pair<std::string, uint64_t>> sample_queries;
    ConvertedDataReader reader(dataset_path);
    int msg_count = 0;
    
    std::cout << "Sampling queries from real dataset...\n";
    reader.iterate([&](const Message& msg) -> bool {
        if (msg_count++ % 1000 == 0) { 
            sample_queries.push_back({msg.topic, msg.timestamp});
        }
        return true;
    });

    std::vector<int> error_bounds = {8, 16, 32, 64, 128};
    std::cout << "ErrorBound\tModel_Size(KB)\tAvg_Query_Latency(us)\n";

    std::string output_dir = "output/results";
    fs::create_directories(output_dir);
    std::string csv_path = output_dir + "/bench_sensitivity.csv";
    bool need_header = !fs::exists(csv_path) || fs::file_size(csv_path) == 0;
    std::ofstream csv(csv_path, std::ios::app);
    if (need_header) {
        csv << "ErrorBound,Model_Size_KB,Avg_Query_Latency_us\n";
    }

    for (int eb : error_bounds) {
        fs::remove_all(path);
        setenv("RTLEX_ERROR_BOUND", std::to_string(eb).c_str(), 1);

        auto engine = EngineFactory::create("rtlex");
        engine->init(path, EngineMode::Write);
        
        ConvertedDataReader data_reader(dataset_path);
        data_reader.iterate([&](const Message& msg) -> bool {
            engine->write(msg);
            return true;
        });
        engine->close(); // 此处触发 RT-LEX flush

        // [修复 filesystem 陷阱]
        size_t model_size = 0;
        for (const auto& entry : fs::recursive_directory_iterator(path)) {
            // 不能用 extension()，必须用 filename()
            if (entry.path().filename().string() == ".model") {
                model_size += fs::file_size(entry.path());
            }
        }

        engine->init(path, EngineMode::Read);
        auto start = std::chrono::high_resolution_clock::now();
        const uint64_t window_ns = 500000000ULL; 
        for (const auto& q : sample_queries) {
            engine->range_query(q.first, q.second, q.second + window_ns);
        }
        auto end = std::chrono::high_resolution_clock::now();
        
        double avg_latency = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count() 
                             / static_cast<double>(sample_queries.size());
        
        std::cout << eb << "\t\t" << model_size / 1024 << "\t\t" << avg_latency << "\n";
        csv << eb << "," << model_size / 1024 << "," << std::fixed << std::setprecision(2) << avg_latency << "\n";
    }
    csv.flush();
    
    fs::remove_all(path);
    return 0;
}
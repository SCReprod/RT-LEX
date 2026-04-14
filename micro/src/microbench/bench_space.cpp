#include "dataset/stream_reader.hpp"
#include <iostream>
#include <vector>
#include <string>
#include <unordered_map>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>

namespace fs = std::filesystem;
using namespace rtlex_bench;

inline uint64_t zigzag_encode(int64_t val) {
    return (val << 1) ^ (val >> 63);
}

inline int bit_width(uint64_t val) {
    if (val == 0) return 1;
    return 64 - __builtin_clzll(val);
}

int main(int argc, char** argv) {
    if (argc < 2) return 1;
    std::string dataset_path = argv[1];

    std::unordered_map<std::string, std::vector<uint64_t>> topic_timestamps;
    ConvertedDataReader reader(dataset_path);
    reader.iterate([&](const Message& msg) -> bool {
        topic_timestamps[msg.topic].push_back(msg.timestamp);
        return true;
    });

    const size_t PAGE_SIZE = 128; 

    std::string output_dir = "output/results";
    fs::create_directories(output_dir);
    std::string csv_path = output_dir + "/bench_index_compression.csv";
    std::ofstream csv(csv_path);
    // 新增一列 Best_MB，代表自适应选择后的最优体积
    csv << "Topic,Messages,Raw_MB,Delta1_MB,Delta2_MB,Best_MB,Compression_Ratio\n";

    std::cout << "\n--- Adaptive Key Sequence Compression (D1 vs D2) ---\n";
    std::cout << std::left << std::setw(25) << "Topic" << std::right << std::setw(10) << "Raw(MB)" 
              << std::setw(10) << "D1(MB)" << std::setw(10) << "D2(MB)" << std::setw(10) << "Best(MB)" 
              << std::setw(10) << "Ratio\n";

    for (auto& [topic, ts] : topic_timestamps) {
        if (ts.size() < 100) continue;
        std::sort(ts.begin(), ts.end()); 

        size_t raw_bits = ts.size() * 64;
        size_t best_total_bits = 0; // 累计每一页的最优 bit 数
        size_t d1_total_bits = 0;
        size_t d2_total_bits = 0;

        for (size_t i = 0; i < ts.size(); i += PAGE_SIZE) {
            size_t end = std::min(i + PAGE_SIZE, ts.size());
            size_t count = end - i;

            // D1 计算
            uint64_t max_d1 = 0;
            for (size_t j = i + 1; j < end; ++j) {
                uint64_t diff = ts[j] - ts[j-1];
                if (diff > max_d1) max_d1 = diff;
            }
            size_t page_d1_bits = 64 + count * bit_width(max_d1);

            // D2 计算
            size_t page_d2_bits = 0;
            if (count > 2) {
                uint64_t max_d2 = 0;
                for (size_t j = i + 2; j < end; ++j) {
                    int64_t d2 = (ts[j] - ts[j-1]) - (ts[j-1] - ts[j-2]);
                    uint64_t zz = zigzag_encode(d2);
                    if (zz > max_d2) max_d2 = zz;
                }
                page_d2_bits = 128 + count * bit_width(max_d2); // 头部两倍开销
            } else {
                page_d2_bits = page_d1_bits; // 元素太少退化为 D1
            }

            d1_total_bits += page_d1_bits;
            d2_total_bits += page_d2_bits;
            // 核心：自适应选择这一页最小的压缩方案
            best_total_bits += std::min(page_d1_bits, page_d2_bits);
        }

        double raw_mb = raw_bits / 8.0 / 1024.0 / 1024.0;
        double d1_mb = d1_total_bits / 8.0 / 1024.0 / 1024.0;
        double d2_mb = d2_total_bits / 8.0 / 1024.0 / 1024.0;
        double best_mb = best_total_bits / 8.0 / 1024.0 / 1024.0;
        double ratio = best_mb / raw_mb;

        std::string disp_topic = topic.length() > 24 ? topic.substr(0, 21) + "..." : topic;
        std::cout << std::left << std::setw(25) << disp_topic << std::right << std::fixed << std::setprecision(3)
                  << std::setw(10) << raw_mb << std::setw(10) << d1_mb << std::setw(10) << d2_mb 
                  << std::setw(10) << best_mb << std::setw(9) << (ratio * 100.0) << "%\n";

        csv << topic << "," << ts.size() << "," << raw_mb << "," << d1_mb << "," << d2_mb << "," 
            << best_mb << "," << ratio << "\n";
    }
    return 0;
}
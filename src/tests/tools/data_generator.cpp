#include <iostream>
#include <vector>
#include <random>
#include <fstream>
#include <filesystem>
#include "common/constants.hpp"

namespace fs = std::filesystem;
using namespace rtlex;

// 定义 Mock 数据的二进制格式头
struct DatasetHeader {
    uint64_t count;
    uint64_t start_timestamp;
    uint64_t period;
    double jitter_range;
};

void generate_dataset(const std::string& filename, size_t count, uint64_t period, double jitter_stddev) {
    std::string path = std::string(TEST_DATA_DIR) + "/" + filename;
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) {
        std::cerr << "Failed to create file: " << path << std::endl;
        exit(1);
    }

    std::cout << "Generating " << filename << " (N=" << count << ", Period=" << period << ")..." << std::endl;

    // 使用随机数生成器模拟 jitter
    std::mt19937_64 rng(42); // 固定种子，保证每次生成的数据一致 (幂等)
    std::normal_distribution<double> dist(0.0, jitter_stddev); // 正态分布噪声

    uint64_t current_ts = 1600000000000000; // Start at some epoch
    
    // 写入 Header
    DatasetHeader header{count, current_ts, period, jitter_stddev};
    ofs.write(reinterpret_cast<const char*>(&header), sizeof(header));

    // 生成并写入数据
    for (size_t i = 0; i < count; ++i) {
        // 理想时间 = Start + i * Period
        // 实际时间 = 理想时间 + Jitter
        // 注意：时间戳必须单调递增，如果噪声太大导致回退，需要修正
        
        int64_t jitter = static_cast<int64_t>(dist(rng));
        uint64_t ts = current_ts + period + jitter;
        
        // 保证严格单调 (Monotonic constraint)
        if (ts <= current_ts) ts = current_ts + 1;
        
        uint64_t ptr = i * 64; // 模拟 offset

        ofs.write(reinterpret_cast<const char*>(&ts), sizeof(ts));
        ofs.write(reinterpret_cast<const char*>(&ptr), sizeof(ptr));

        current_ts = ts;
    }

    std::cout << "Saved to " << path << std::endl;
}

int main() {
    // 1. 理想情况：极小抖动
    generate_dataset("dataset_clean.bin", 100000, 10000, 5.0); // 10ms period, +/- 5us jitter

    // 2. 真实情况：较大抖动 (模拟网络延迟或调度波动)
    generate_dataset("dataset_noisy.bin", 200000, 10000, 2000.0); // 10ms period, +/- 2ms jitter
    
    // 3. 稀疏情况：大周期
    generate_dataset("dataset_sparse.bin", 50000, 1000000, 100.0); // 1s period

    return 0;
}
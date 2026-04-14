#include <iostream>
#include <filesystem>
#include <vector>
#include <chrono>
#include <random>
#include "core/topic_manager.hpp"

namespace fs = std::filesystem;
using namespace rtlex;

struct ImuData {
    double ax, ay, az;
    double gx, gy, gz;
};

int main() {
    std::string root_dir = "workspace_test";
    if (fs::exists(root_dir)) fs::remove_all(root_dir);
    
    core::TopicManager manager(root_dir);

    const size_t n_records = 500000;
    const uint64_t start_time = 1600000000000000;
    const uint64_t period = 10000; 
    
    std::cout << "Writing " << n_records << " records..." << std::endl;
    auto t1 = std::chrono::high_resolution_clock::now();

    ImuData dummy{1,2,3,4,5,6};
    for (size_t i = 0; i < n_records; ++i) {
        uint64_t ts = start_time + i * period + (rand() % 10);
        manager.append("sensor_imu", ts, &dummy, sizeof(dummy));
    }

    auto t2 = std::chrono::high_resolution_clock::now();
    double ms = std::chrono::duration_cast<std::chrono::milliseconds>(t2 - t1).count();
    
    std::cout << "Done in " << ms << " ms (" << (n_records / ms) * 1000 << " ops/s)" << std::endl;

    // Verify
    uint64_t target_ts = start_time + 100 * period;
    uint64_t result = manager.search("sensor_imu", target_ts);
    std::cout << "Search " << target_ts << " -> Offset: " << result << std::endl;

    return 0;
}
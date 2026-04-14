#include <gtest/gtest.h>
#include "core/rt_lex.hpp"
#include <filesystem>
#include <vector>
#include <cstring>

namespace fs = std::filesystem;

class MemoryApiTest : public ::testing::Test {
protected:
    std::string test_dir_;

    void SetUp() override {
        test_dir_ = std::string(TEST_DATA_DIR) + "/memory_api_test";
        fs::remove_all(test_dir_);
        fs::create_directories(test_dir_);
    }

    void TearDown() override { fs::remove_all(test_dir_); }
};

TEST_F(MemoryApiTest, MetadataMemoryIsSmall) {
    auto bag = std::make_unique<rtlex::Bag>();
    bag->open(test_dir_, rtlex::BagMode::Write);

    // Register 4 topics with different fixed sizes
    bag->register_topic("imu", true, 64);
    bag->register_topic("cam0", true, 1024);
    bag->register_topic("cam1", true, 1024);
    bag->register_topic("keyframe", false, 0);

    // Write 1000 messages across all topics
    std::vector<uint8_t> imu_buf(64, 0xAA);
    std::vector<uint8_t> cam_buf(1024, 0xBB);
    std::vector<uint8_t> kf_buf(512 * 1024, 0xCC); // 512KB variable-length keyframe

    uint64_t ts = 1000000000ULL; // 1 second in ns
    for (int i = 0; i < 250; ++i) {
        bag->write("imu", ts, imu_buf.data(), imu_buf.size());
        ts += 5000000; // 5ms
    }
    for (int i = 0; i < 250; ++i) {
        bag->write("cam0", ts, cam_buf.data(), cam_buf.size());
        ts += 50000000; // 50ms
    }
    for (int i = 0; i < 250; ++i) {
        bag->write("cam1", ts, cam_buf.data(), cam_buf.size());
        ts += 50000000;
    }
    for (int i = 0; i < 250; ++i) {
        bag->write("keyframe", ts, kf_buf.data(), kf_buf.size());
        ts += 200000000; // 200ms
    }

    size_t mem_bytes = bag->get_memory_usage_bytes();
    EXPECT_GT(mem_bytes, 0u) << "Memory usage must be non-zero after writes";
    EXPECT_LT(mem_bytes, 10u * 1024 * 1024)
        << "Metadata memory must be < 10 MB, got " << (mem_bytes / (1024.0 * 1024.0)) << " MB";

    std::cout << "[MemoryApiTest] get_memory_usage_bytes() = "
              << mem_bytes << " bytes ("
              << (mem_bytes / 1024.0) << " KB)" << std::endl;

    bag->close();
}

TEST_F(MemoryApiTest, ZeroBeforeAnyWrites) {
    auto bag = std::make_unique<rtlex::Bag>();
    bag->open(test_dir_, rtlex::BagMode::Write);

    // No topics registered, no writes — should be 0
    size_t mem_bytes = bag->get_memory_usage_bytes();
    EXPECT_EQ(mem_bytes, 0u);

    bag->close();
}

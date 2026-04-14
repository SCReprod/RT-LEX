#include <gtest/gtest.h>
#include "storage/raw_data_log.hpp"
#include <filesystem>
#include <fstream>
#include <vector>
#include <cstring>

namespace fs = std::filesystem;
using namespace rtlex::storage;

class RawDataLogTest : public ::testing::Test {
protected:
    // 使用目录来存放分段文件，方便一次性清理
    std::string test_dir = "test_raw_log_dir";
    std::string test_file_path;

    void SetUp() override {
        if (fs::exists(test_dir)) fs::remove_all(test_dir);
        fs::create_directories(test_dir);
        // SegmentedFile 会自动生成 .0, .1 后缀
        test_file_path = test_dir + "/test_raw.scd";
    }

    void TearDown() override {
        if (fs::exists(test_dir)) fs::remove_all(test_dir);
    }
};

TEST_F(RawDataLogTest, ReadWriteRoundTrip) {
    uint64_t ts1 = 1000;
    std::string data1 = "Message One";
    uint64_t offset1 = 0;

    uint64_t ts2 = 2000;
    std::vector<uint8_t> data2 = {0xDE, 0xAD, 0xBE, 0xEF};
    uint64_t offset2 = 0;

    // 1. Write
    {
        RawDataLog log(test_file_path);
        offset1 = log.append(ts1, data1.data(), data1.size());
        offset2 = log.append(ts2, data2.data(), data2.size());
        
        // Offset2 should be > Offset1
        EXPECT_GT(offset2, offset1);
    }

    // 2. Read
    {
        RawDataLog log(test_file_path);
        
        // Read Message 1
        auto msg1 = log.read(offset1);
        ASSERT_TRUE(msg1.has_value());
        EXPECT_EQ(msg1->timestamp, ts1);
        std::string read_data1(msg1->data.begin(), msg1->data.end());
        EXPECT_EQ(read_data1, data1);

        // Read Message 2
        auto msg2 = log.read(offset2);
        ASSERT_TRUE(msg2.has_value());
        EXPECT_EQ(msg2->timestamp, ts2);
        ASSERT_EQ(msg2->data.size(), data2.size());
        EXPECT_EQ(std::memcmp(msg2->data.data(), data2.data(), data2.size()), 0);

        // Read Invalid Offset
        // 注意：SegmentedFile 会根据 offset 计算段索引，
        // 如果 offset 很大，会试图访问不存在的段，此时应该安全返回 nullopt
        auto msg_invalid = log.read(99999999);
        EXPECT_FALSE(msg_invalid.has_value());
    }
}
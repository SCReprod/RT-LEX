#include <gtest/gtest.h>
#include "core/rt_lex.hpp"
#include <filesystem>
#include <vector>
#include <string>

namespace fs = std::filesystem;
using namespace rtlex;

class FrontendTest : public ::testing::Test {
protected:
    std::string ws_path = "test_bag_workspace";

    void SetUp() override {
        if (fs::exists(ws_path)) fs::remove_all(ws_path);
    }

    void TearDown() override {
        if (fs::exists(ws_path)) fs::remove_all(ws_path);
    }
};

struct Point {
    double x, y, z;
};

TEST_F(FrontendTest, BagWriteAndReadAt) {
    std::string topic = "lidar";
    
    // 1. Write Mode (Default Variable Length)
    {
        Bag bag;
        ASSERT_NO_THROW(bag.open(ws_path, BagMode::Write));

        for (int i = 0; i < 100; ++i) {
            uint64_t ts = 1000 + i * 10; 
            Point p{double(i), double(i*2), double(i*3)};
            bag.write(topic, ts, &p, sizeof(p));
        }
        bag.close();
    }

    // 2. Read Mode
    {
        Bag bag;
        ASSERT_NO_THROW(bag.open(ws_path, BagMode::Read));

        auto msg_exact = bag.read_at(topic, 1050);
        ASSERT_TRUE(msg_exact.has_value());
        EXPECT_EQ(msg_exact->timestamp, 1050);
        
        const Point* p_out = reinterpret_cast<const Point*>(msg_exact->data.data());
        EXPECT_DOUBLE_EQ(p_out->x, 5.0); 

        auto msg_future = bag.read_at(topic, 3000);
        EXPECT_FALSE(msg_future.has_value());
    }
}

TEST_F(FrontendTest, FixedLengthMode) {
    std::string topic = "imu_fixed";
    uint32_t record_size = sizeof(Point);

    // 1. Write Fixed Length
    {
        Bag bag;
        bag.open(ws_path, BagMode::Write);
        
        // Register as fixed length
        bag.register_topic(topic, true, record_size);

        for (int i = 0; i < 100; ++i) {
            uint64_t ts = 2000 + i * 10; 
            Point p{double(i), double(i), double(i)};
            bag.write(topic, ts, &p, sizeof(p));
        }
        bag.close();
    }

    // 2. Verify Artifacts
    std::string topic_dir = ws_path + "/" + topic;
    EXPECT_TRUE(fs::exists(topic_dir + "/.pck"));
    
    // [IMPORTANT] Verify logic: .scd exists, .ptr does NOT exist
    EXPECT_TRUE(fs::exists(topic_dir + "/.scd")); 
    EXPECT_FALSE(fs::exists(topic_dir + "/.ptr")); 

    // 3. Read Verification
    {
        Bag bag;
        bag.open(ws_path, BagMode::Read);

        auto msg = bag.read_at(topic, 2050);
        ASSERT_TRUE(msg.has_value());
        EXPECT_EQ(msg->timestamp, 2050);
        
        const Point* p_out = reinterpret_cast<const Point*>(msg->data.data());
        EXPECT_DOUBLE_EQ(p_out->x, 5.0);
    }
}

TEST_F(FrontendTest, MultiTopicInterop) {
    {
        Bag bag;
        bag.open(ws_path, BagMode::Write);
        
        std::string s1 = "data1";
        std::string s2 = "data2";
        
        bag.write("topic_A", 100, s1.data(), s1.size());
        bag.write("topic_B", 100, s2.data(), s2.size());
        bag.write("topic_A", 200, s1.data(), s1.size());
    }

    {
        Bag bag;
        bag.open(ws_path, BagMode::Read);
        
        auto msgA = bag.read_at("topic_A", 100);
        ASSERT_TRUE(msgA.has_value());
        std::string resA(msgA->data.begin(), msgA->data.end());
        EXPECT_EQ(resA, "data1");
    }
}
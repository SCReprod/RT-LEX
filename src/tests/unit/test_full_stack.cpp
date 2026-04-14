#include <gtest/gtest.h>
#include "core/topic_manager.hpp"
#include <filesystem>
#include <vector>
#include <iostream> 

namespace fs = std::filesystem;
using namespace rtlex::core;

class FullStackTest : public ::testing::Test {
protected:
    std::string root_dir = "test_full_stack_ws";

    void SetUp() override {
        if (fs::exists(root_dir)) fs::remove_all(root_dir);
    }

    void TearDown() override {
        if (fs::exists(root_dir)) fs::remove_all(root_dir);
    }
};

TEST_F(FullStackTest, EndToEndWrite) {
    std::cerr << "[TEST] Starting EndToEndWrite..." << std::endl;
    TopicManager manager(root_dir);
    std::string topic = "sensor_imu";
    
    struct Data { double x, y, z; };
    Data d{1.0, 2.0, 3.0};

    // Write 1000 msgs
    for (uint64_t i = 0; i < 1000; ++i) {
        manager.append(topic, 1000 + i * 10, &d, sizeof(Data));
    }
}

TEST_F(FullStackTest, VerifyFileArtifacts) {
    std::cerr << "[TEST] Starting VerifyFileArtifacts..." << std::endl;
    {
        TopicManager manager(root_dir);
        double d = 0;

        // 1. Variable Length Topic
        manager.append("var_topic", 1000, &d, sizeof(d));

        // 2. Fixed Length Topic
        manager.register_topic("fix_topic", true, sizeof(d));
        manager.append("fix_topic", 1000, &d, sizeof(d));
    }

    // Verify Variable Length (Should have .ptr)
    std::string var_dir = root_dir + "/var_topic";
    
    // [CHANGED] Expect single files (.ptr, .pck) instead of segmented (.ptr.0, .pck.0)
    EXPECT_TRUE(fs::exists(var_dir + "/.ptr")); 
    EXPECT_TRUE(fs::exists(var_dir + "/.pck"));

    // Verify Fixed Length (Should NOT have .ptr)
    std::string fix_dir = root_dir + "/fix_topic";
    EXPECT_TRUE(fs::exists(fix_dir + "/.pck"));
    
    // [CRITICAL CHECK] Fixed mode means NO .ptr file
    EXPECT_FALSE(fs::exists(fix_dir + "/.ptr")); 
    
    EXPECT_TRUE(fs::exists(root_dir + "/metadata.yaml"));
}
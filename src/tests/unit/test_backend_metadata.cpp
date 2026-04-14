#include <gtest/gtest.h>
#include "core/backend_metadata.hpp"
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using namespace rtlex::core;

class MetadataTest : public ::testing::Test {
protected:
    std::string test_dir = "test_metadata_ws";

    void SetUp() override {
        if (fs::exists(test_dir)) fs::remove_all(test_dir);
        fs::create_directories(test_dir);
    }

    void TearDown() override {
        if (fs::exists(test_dir)) fs::remove_all(test_dir);
    }
};

TEST_F(MetadataTest, UpdateAndSave) {
    // 1. Update stats
    {
        MetadataManager mgr(test_dir);
        
        // Topic A: Variable Length (Default)
        mgr.update_topic("camera_front", 100);
        mgr.update_topic("camera_front", 200);

        // Topic B: Fixed Length (Explicit Register)
        mgr.register_topic("imu", true, 64);
        mgr.update_topic("imu", 1000);
    } // Destructor triggers save()

    // 2. Check file existence
    std::string yaml_path = test_dir + "/metadata.yaml";
    ASSERT_TRUE(fs::exists(yaml_path));

    // 3. Simple Content Verification
    std::ifstream ifs(yaml_path);
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());

    // Check Topic A (Camera)
    EXPECT_NE(content.find("name: camera_front"), std::string::npos);
    EXPECT_NE(content.find("is_fixed_length: false"), std::string::npos); // Default

    // Check Topic B (IMU)
    EXPECT_NE(content.find("name: imu"), std::string::npos);
    EXPECT_NE(content.find("is_fixed_length: true"), std::string::npos);
    EXPECT_NE(content.find("fixed_record_size: 64"), std::string::npos);
}
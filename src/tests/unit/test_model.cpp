#include <gtest/gtest.h>
#include "model/segmented_model.hpp"
#include <filesystem>
#include <iostream>

namespace fs = std::filesystem;
using namespace rtlex;
using namespace rtlex::model;

class ModelTest : public ::testing::Test {
protected:
    std::string test_file = "test_model_data.model";

    void SetUp() override {
        if (fs::exists(test_file)) fs::remove(test_file);
    }

    void TearDown() override {
        if (fs::exists(test_file)) fs::remove(test_file);
    }
};

TEST_F(ModelTest, LinearFitPerfect) {
    // 1. Write Phase
    {
        SegmentedModel model(test_file, 1.0); // epsilon = 1
        
        // y = 2x + 100
        // Write 200 points to trigger at least one flush (buffer size 128)
        for (int i = 0; i < 200; ++i) {
            model.append(i * 10, i * 20 + 100);
        }
        // Destructor called here, should sync and truncate file
    }

    // Ensure file exists
    ASSERT_TRUE(fs::exists(test_file));
    ASSERT_GT(fs::file_size(test_file), 0);

    // 2. Read Phase
    {
        SegmentedModel reader(test_file, 1.0);
        
        // Predict for key = 500 (should be in the first segment)
        // x = 500 -> y = 1100
        auto result = reader.predict(500);
        
        std::cout << "Predict(500) -> Pos: " << result.first << ", Error: " << result.second << std::endl;

        EXPECT_NEAR(result.first, 1100, 5); 
    }
}
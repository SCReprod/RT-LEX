#include <gtest/gtest.h>
#include "storage/paged_index.hpp"
#include <vector>
#include <fstream>
#include <algorithm>
#include <filesystem>

using namespace rtlex;
using namespace rtlex::storage;

struct KeyVal {
    uint64_t ts;
    uint64_t ptr;
};

// 辅助类：加载 Mock 数据
class DatasetLoader {
public:
    static std::vector<KeyVal> load(const std::string& filename) {
        std::string path = std::string(TEST_DATA_DIR) + "/" + filename;
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) throw std::runtime_error("Cannot open dataset: " + path);

        uint64_t header_buf[4]; 
        ifs.read(reinterpret_cast<char*>(header_buf), sizeof(header_buf));
        uint64_t count = header_buf[0];

        std::vector<KeyVal> data(count);
        ifs.read(reinterpret_cast<char*>(data.data()), count * sizeof(KeyVal));
        return data;
    }
};

enum class IndexMode {
    UsePointers,
    NoPointers // Fixed Length Mode
};

// Parameter: <DatasetName, IndexMode>
class IndexCorrectnessTest : public ::testing::TestWithParam<std::tuple<std::string, IndexMode>> {
protected:
    std::string db_path = "test_db_index";

    void SetUp() override {
        if (std::filesystem::exists(db_path)) std::filesystem::remove_all(db_path);
        std::filesystem::create_directories(db_path);
    }
};

INSTANTIATE_TEST_SUITE_P(
    Datasets,
    IndexCorrectnessTest,
    ::testing::Combine(
        ::testing::Values("dataset_clean.bin", "dataset_noisy.bin"),
        ::testing::Values(IndexMode::UsePointers, IndexMode::NoPointers)
    )
);

TEST_P(IndexCorrectnessTest, WriteAndSearchVerification) {
    auto [dataset_name, mode] = GetParam();
    auto ground_truth = DatasetLoader::load(dataset_name);
    ASSERT_FALSE(ground_truth.empty());

    std::string pck_file = db_path + "/.pck";
    std::string ptr_file = db_path + "/.ptr";

    PagedIndex::Config config;
    config.page_size = 1024;
    config.flush_threshold = 128;
    config.use_pointers = (mode == IndexMode::UsePointers);

    // 1. Build Index
    {
        PagedIndex index(pck_file, ptr_file, config);
        for (size_t i = 0; i < ground_truth.size(); ++i) {
            const auto& kv = ground_truth[i];
            if (mode == IndexMode::UsePointers) {
                index.append(kv.ts, kv.ptr);
            } else {
                // Fixed length mode: pass 0 or anything, it should be ignored
                index.append(kv.ts, 0);
            }
        }
    }

    // 2. Verification
    {
        PagedIndex index(pck_file, ptr_file, config); 
        
        size_t step = std::max(size_t(1), ground_truth.size() / 500); 
        
        for (size_t i = 0; i < ground_truth.size(); i += step) {
            uint64_t target_ts = ground_truth[i].ts;
            uint64_t approx_rank = i; 
            uint64_t error_bound = 100;
            
            uint64_t result = index.search(approx_rank, target_ts, error_bound);
            
            // Expected Logic
            auto it = std::lower_bound(ground_truth.begin(), ground_truth.end(), target_ts, 
                [](const KeyVal& kv, uint64_t val) {
                    return kv.ts < val;
                });
            
            uint64_t expected_val = 0;
            if (it != ground_truth.end()) {
                if (mode == IndexMode::UsePointers) {
                    expected_val = it->ptr;
                } else {
                    // In NoPointer mode, expect the Global Index (Rank)
                    expected_val = std::distance(ground_truth.begin(), it);
                }
            } else {
                // If not found logic... (Assuming test datasets are within range)
            }

            ASSERT_EQ(result, expected_val) 
                << "Mismatch at index " << i 
                << " Mode: " << (mode == IndexMode::UsePointers ? "Ptr" : "NoPtr");
        }
    }
}
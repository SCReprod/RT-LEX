#include <gtest/gtest.h>
#include "common/bit_packer.hpp"
#include <vector>
#include <random>

using namespace rtlex::common;

class BitPackerTest : public ::testing::Test {
protected:
    // Helper to adapt to the pointer-based unpack API
    std::vector<int64_t> unpack_helper(const std::vector<uint8_t>& packed, size_t count) {
        std::vector<int64_t> out;
        BitPacker::unpack(packed.data(), count, out);
        return out;
    }
};

TEST_F(BitPackerTest, AllZeros) {
    std::vector<int64_t> input(100, 0);
    auto packed = BitPacker::pack(input);
    
    // Header(1) + Padding(16)
    EXPECT_GE(packed.size(), 17);
    EXPECT_EQ(packed[0], 0);

    auto unpacked = unpack_helper(packed, input.size());
    EXPECT_EQ(unpacked.size(), input.size());
    for (auto v : unpacked) {
        EXPECT_EQ(v, 0);
    }
}

TEST_F(BitPackerTest, SmallPositiveValues) {
    std::vector<int64_t> input = {0, 1, 2, 5, 10, 3, 7};
    auto packed = BitPacker::pack(input);
    
    // 验证逻辑
    auto unpacked = unpack_helper(packed, input.size());
    EXPECT_EQ(unpacked, input);
}

TEST_F(BitPackerTest, NegativeValuesZigZag) {
    std::vector<int64_t> input = {0, -1, 1, -2, 2, -100, 100};
    auto packed = BitPacker::pack(input);
    
    auto unpacked = unpack_helper(packed, input.size());
    EXPECT_EQ(unpacked, input);
}

TEST_F(BitPackerTest, LargeRandomPositiveData) {
    std::vector<int64_t> input;
    std::mt19937 rng(42);
    // 包含正负数，测试 ZigZag 和 跨边界逻辑
    std::uniform_int_distribution<int64_t> dist(-10000, 10000); 

    for (int i = 0; i < 10000; ++i) {
        input.push_back(dist(rng));
    }

    auto packed = BitPacker::pack(input);
    auto unpacked = unpack_helper(packed, input.size());

    EXPECT_EQ(unpacked, input);
}

TEST_F(BitPackerTest, BoundaryBitWidths) {
    // 64-bit 满宽测试
    std::vector<int64_t> input = {
        0, 
        std::numeric_limits<int64_t>::max(), 
        std::numeric_limits<int64_t>::min(),
        123456789012345
    };
    
    auto packed = BitPacker::pack(input);
    auto unpacked = unpack_helper(packed, input.size());
    
    EXPECT_EQ(unpacked, input);
}
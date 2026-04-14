#pragma once

#include <vector>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <cmath>

namespace rtlex::common {

class BitPacker {
public:
    // -------------------------------------------------------------------------
    // ZigZag Encoding / Decoding (处理负数)
    // -------------------------------------------------------------------------
    static inline uint64_t zigzag_encode(int64_t n) {
        return (static_cast<uint64_t>(n) << 1) ^ (static_cast<uint64_t>(n >> 63));
    }

    static inline int64_t zigzag_decode(uint64_t n) {
        return static_cast<int64_t>((n >> 1) ^ (-(n & 1)));
    }

    // -------------------------------------------------------------------------
    // High-Performance Pack
    // Format: [BitWidth(1B)] [Data...] [Padding(16B)]
    // Padding 确保 Unpack 时可以安全进行 128-bit Unaligned Load
    // -------------------------------------------------------------------------
    static std::vector<uint8_t> pack(const std::vector<int64_t>& values) {
        if (values.empty()) return {0}; // Width=0

        // 1. 计算最大位宽
        uint8_t max_bits = 0;
        for (auto v : values) {
            uint64_t z = zigzag_encode(v);
            if (z != 0) {
                uint8_t b = 64 - __builtin_clzll(z);
                if (b > max_bits) max_bits = b;
            }
        }

        // 2. 预分配 (Header + Payload + Padding)
        size_t total_bits = values.size() * max_bits;
        size_t payload_bytes = (total_bits + 7) / 8;
        
        std::vector<uint8_t> buffer;
        buffer.reserve(1 + payload_bytes + 16);
        
        // Header: BitWidth
        buffer.push_back(max_bits);

        if (max_bits == 0) {
            // 即便全0，也填充padding以防越界读取
            buffer.insert(buffer.end(), 16, 0);
            return buffer;
        }

        // 3. 紧凑流式写入 (Little Endian)
        unsigned __int128 accumulator = 0;
        int bits_filled = 0;

        for (auto v : values) {
            uint64_t z = zigzag_encode(v);
            
            // 将数据放入累加器
            accumulator |= (static_cast<unsigned __int128>(z) << bits_filled);
            bits_filled += max_bits;

            // 刷出完整的字节
            while (bits_filled >= 8) {
                buffer.push_back(static_cast<uint8_t>(accumulator));
                accumulator >>= 8;
                bits_filled -= 8;
            }
        }
        
        // 刷出剩余位
        if (bits_filled > 0) {
            buffer.push_back(static_cast<uint8_t>(accumulator));
        }

        // 4. [CRITICAL] Safety Padding
        // 追加 16字节 0，允许 Unpack 做宽字读取而不越界
        buffer.insert(buffer.end(), 16, 0);

        return buffer;
    }

    // -------------------------------------------------------------------------
    // Stateless Unpack (编译器自动向量化优化友好)
    // -------------------------------------------------------------------------
    static void unpack(const uint8_t* ptr, size_t count, std::vector<int64_t>& out) {
        out.resize(count);
        if (count == 0) return;

        uint8_t bit_width = ptr[0];
        const uint8_t* data = ptr + 1; // Payload start
        
        if (bit_width == 0) {
            std::fill(out.begin(), out.end(), 0);
            return;
        }

        uint64_t mask = (bit_width == 64) ? ~0ULL : ((1ULL << bit_width) - 1);

        // [OPTIMIZATION] Stateless Loop
        // 这里的 i 循环没有数据依赖，现代编译器 (O2/O3) 会自动展开并使用 SIMD 指令。
        for (size_t i = 0; i < count; ++i) {
            size_t total_bit_offset = i * bit_width;
            size_t byte_idx = total_bit_offset / 8;
            size_t bit_shift = total_bit_offset % 8;
            
            // Fast Path: Unaligned Load 16 Bytes (128 bits)
            // 依靠 pack 阶段的 Padding，这里即使是最后一个元素也安全。
            
            uint64_t lo, hi;
            std::memcpy(&lo, data + byte_idx, 8);
            std::memcpy(&hi, data + byte_idx + 8, 8);
            
            unsigned __int128 val = (static_cast<unsigned __int128>(hi) << 64) | lo;
            
            // 提取 & 解码
            uint64_t raw = static_cast<uint64_t>(val >> bit_shift) & mask;
            out[i] = zigzag_decode(raw);
        }
    }
};

} // namespace rtlex::common
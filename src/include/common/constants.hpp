#pragma once
#include <cstdint>
#include <cstddef>

namespace rtlex {
    using KeyType = uint64_t;   // Timestamp (nanoseconds)
    using ValType = uint64_t;   // Offset or Index

    // 系统默认配置
    namespace defaults {
        constexpr double MODEL_EPSILON = 8.0;              // 分段模型误差界限
        constexpr size_t PAGE_FLUSH_THRESHOLD = 512;       // 页flush阈值
        constexpr size_t INITIAL_MMAP_SIZE = 4 * 1024 * 1024;  // 4MB
        constexpr size_t MAX_MMAP_SIZE = 64 * 1024 * 1024;     // 64MB
        constexpr double MMAP_GROWTH_FACTOR = 1.5;         // 扩容因子
    }
}
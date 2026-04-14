#pragma once
#include <vector>
#include <cstdint>
#include <immintrin.h>
#include "common/bit_packer.hpp"
#include "common/constants.hpp"

namespace rtlex::storage {

class SlidingWindow {
public:
    SlidingWindow() : global_start_idx_(0), valid_(false) {}

    void load(uint64_t global_idx, 
              uint64_t start_key, 
              int64_t start_delta, 
              const uint8_t* compressed_payload, 
              size_t payload_size,
              uint32_t count,
              const std::vector<uint64_t>* external_pointers = nullptr) {
        
        if (valid_ && global_start_idx_ == global_idx && keys_.size() == count) {
            return; 
        }

        global_start_idx_ = global_idx;
        keys_.resize(count);
        
        if (external_pointers) {
            pointers_ = *external_pointers; 
        } else {
            pointers_.clear();
        }

        if (count == 0) {
            valid_ = true;
            return;
        }

        keys_[0] = start_key;
        if (count > 1) {
            keys_[1] = start_key + start_delta;
        }

        if (count > 2) {
            rtlex::common::BitPacker::unpack(compressed_payload, count - 2, delta2_buffer_);

            int64_t current_delta = start_delta;
            uint64_t current_key = keys_[1];
            
            for (size_t i = 0; i < delta2_buffer_.size(); ++i) {
                current_delta += delta2_buffer_[i];
                current_key += current_delta;
                keys_[i + 2] = current_key;
            }
        }
        valid_ = true;
    }

    uint64_t search(uint64_t target_key, uint64_t error_bound, bool return_pointer) const {
        if (!valid_ || keys_.empty()) return 0;

        if (target_key < keys_.front()) return return_pointer && !pointers_.empty() ? pointers_.front() : global_start_idx_;
        if (target_key > keys_.back()) return return_pointer && !pointers_.empty() ? pointers_.back() : global_start_idx_ + keys_.size() - 1;

        size_t local_idx = simd_lower_bound(target_key);
        
        if (return_pointer && !pointers_.empty()) {
            return pointers_[local_idx];
        } else {
            return global_start_idx_ + local_idx;
        }
    }

    // [新增] 暴露给 PagedIndex::scan 使用的接口
    size_t size() const { return keys_.size(); }
    
    uint64_t get_key(size_t idx) const {
        if (idx >= keys_.size()) return 0;
        return keys_[idx];
    }

    uint64_t get_pointer(size_t idx) const {
        if (pointers_.empty() || idx >= pointers_.size()) return 0;
        return pointers_[idx];
    }
    
    // [新增] 提供给 scan 确定起始位置
    size_t lower_bound_index(uint64_t target) const {
        if (!valid_ || keys_.empty()) return 0;
        return simd_lower_bound(target);
    }

private:
    uint64_t global_start_idx_;
    std::vector<uint64_t> keys_;
    std::vector<uint64_t> pointers_;
    std::vector<int64_t> delta2_buffer_; 
    bool valid_;

    size_t simd_lower_bound(uint64_t target) const {
        size_t n = keys_.size();
        size_t i = 0;

#ifdef __AVX2__
        if (n >= 8) {
            // Placeholder: 实际的 AVX2 实现需要处理有符号/无符号比较的 edge cases
            // 当前版本为避免编译警告，暂仅使用标量扫描。
            // 真正的 SIMD 优化应包含: _mm256_set1_epi64x, _mm256_cmpgt_epi64 (带offset shift)
            // 和 _mm256_movemask_pd
            
            // 为了消除 unused variable 警告，这里完全移除未使用变量
        }
#endif
        // Scalar Fallback (Linear Scan)
        // 对于小的 sliding window (e.g. 1000 items)，线性扫描配合 prefetch 往往比二分更快且对分支预测友好
        for (; i < n; ++i) {
            if (keys_[i] >= target) return i;
        }
        return n - 1;
    }
};

} // namespace rtlex::storage
#pragma once
#include <vector>
#include <utility>
#include <atomic>
#include "common/mmap_file.hpp"
#include "common/constants.hpp"

namespace rtlex::model {

struct alignas(32) DiskSegment {
    KeyType start_key;
    double slope;
    double intercept;
    uint32_t count;
    uint32_t reserved;
};

static_assert(sizeof(DiskSegment) == 32, "DiskSegment must be 32 bytes");

struct ModelConfig {
    double epsilon = 8.0;
    size_t max_buffer_size = 256;
};

class SegmentedModel {
public:
    SegmentedModel(const std::string& path, double epsilon);
    SegmentedModel(const std::string& path, const ModelConfig& config);
    
    ~SegmentedModel();

    SegmentedModel(const SegmentedModel&) = delete;
    SegmentedModel& operator=(const SegmentedModel&) = delete;
    
    void append(KeyType key, uint64_t actual_position);
    void flush();
    
    std::pair<size_t, size_t> predict(KeyType key) const;
    
    size_t segment_count() const;
    const ModelConfig& config() const { return config_; }

    /// Return heap-allocated (non-mmap) memory in bytes.
    size_t get_heap_memory_bytes() const;

private:
    common::MMapFile mmap_;
    ModelConfig config_;
    
    struct BuildState {
        KeyType first_key = 0;
        uint64_t first_position = 0;
        KeyType last_key = 0;
        uint64_t last_position = 0;
        
        double slope_low = 0;
        double slope_high = 0;
        bool cone_initialized = false;
        
        std::vector<std::pair<KeyType, uint64_t>> buffer;
        
        void reset() {
            first_key = last_key = 0;
            first_position = last_position = 0;
            slope_low = slope_high = 0;
            cone_initialized = false;
            buffer.clear();
        }
    } state_;
    
    std::atomic<size_t> segment_count_{0};

    void flush_segment();
    bool try_extend_cone(KeyType key, uint64_t position);
};

} // namespace rtlex::model
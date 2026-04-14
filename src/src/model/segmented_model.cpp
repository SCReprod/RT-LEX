#include "model/segmented_model.hpp"
#include <cmath>
#include <algorithm>

namespace rtlex::model {

SegmentedModel::SegmentedModel(const std::string& path, double epsilon)
    : SegmentedModel(path, ModelConfig{.epsilon = epsilon}) {}

SegmentedModel::SegmentedModel(const std::string& path, const ModelConfig& config)
    : mmap_(path, 0, true), config_(config) {
    
    size_t file_size = mmap_.bytes_written();
    if (file_size > 0) {
        segment_count_.store(file_size / sizeof(DiskSegment), std::memory_order_relaxed);
    }
    
    state_.buffer.reserve(config_.max_buffer_size);
}

SegmentedModel::~SegmentedModel() {
    flush();
}

bool SegmentedModel::try_extend_cone(KeyType key, uint64_t position) {
    if (!state_.cone_initialized) {
        return true;
    }
    
    double dx = static_cast<double>(key - state_.first_key);
    if (dx <= 0) return false;
    
    double dy = static_cast<double>(position - state_.first_position);
    double slope = dy / dx;
    
    double err_slope = config_.epsilon / dx;
    double new_slope_low = slope - err_slope;
    double new_slope_high = slope + err_slope;
    
    double intersect_low = std::max(state_.slope_low, new_slope_low);
    double intersect_high = std::min(state_.slope_high, new_slope_high);
    
    if (intersect_low > intersect_high) {
        return false;
    }
    
    state_.slope_low = intersect_low;
    state_.slope_high = intersect_high;
    return true;
}

void SegmentedModel::append(KeyType key, uint64_t actual_position) {
    // 写操作 - 单 writer，不需要锁 state_
    if (state_.buffer.empty()) {
        state_.first_key = key;
        state_.first_position = actual_position;
        state_.last_key = key;
        state_.last_position = actual_position;
        state_.cone_initialized = false;
        state_.buffer.push_back({key, actual_position});
        return;
    }
    
    if (!state_.cone_initialized) {
        double dx = static_cast<double>(key - state_.first_key);
        if (dx > 0) {
            double dy = static_cast<double>(actual_position - state_.first_position);
            double slope = dy / dx;
            double err_slope = config_.epsilon / dx;
            state_.slope_low = slope - err_slope;
            state_.slope_high = slope + err_slope;
            state_.cone_initialized = true;
        }
        state_.last_key = key;
        state_.last_position = actual_position;
        state_.buffer.push_back({key, actual_position});
    } else if (try_extend_cone(key, actual_position)) {
        state_.last_key = key;
        state_.last_position = actual_position;
        state_.buffer.push_back({key, actual_position});
    } else {
        flush_segment();
        
        state_.first_key = key;
        state_.first_position = actual_position;
        state_.last_key = key;
        state_.last_position = actual_position;
        state_.cone_initialized = false;
        state_.buffer.push_back({key, actual_position});
    }
    
    if (state_.buffer.size() >= config_.max_buffer_size) {
        flush_segment();
    }
}

void SegmentedModel::flush_segment() {
    if (state_.buffer.empty()) return;
    
    double final_slope = 0;
    if (state_.cone_initialized) {
        final_slope = (state_.slope_low + state_.slope_high) / 2.0;
    } else if (state_.buffer.size() > 1) {
        double dx = static_cast<double>(state_.last_key - state_.first_key);
        double dy = static_cast<double>(state_.last_position - state_.first_position);
        final_slope = (dx > 0) ? dy / dx : 0;
    }
    
    DiskSegment seg;
    seg.start_key = state_.first_key;
    seg.slope = final_slope;
    seg.intercept = static_cast<double>(state_.first_position);
    seg.count = static_cast<uint32_t>(state_.buffer.size());
    seg.reserved = 0;
    
    // mmap_.append 内部会在扩容时获取写锁
    mmap_.append(&seg, sizeof(DiskSegment));
    segment_count_.fetch_add(1, std::memory_order_release);
    
    state_.reset();
}

void SegmentedModel::flush() {
    flush_segment();
    mmap_.sync(true);
}

std::pair<size_t, size_t> SegmentedModel::predict(KeyType key) const {
    size_t num_segs = segment_count_.load(std::memory_order_acquire);
    if (num_segs == 0) return {0, static_cast<size_t>(config_.epsilon) + 1};
    
    // Lock-free: DiskSegment 是定长 append-only 数据。
    // acquire 加载 segment_count_ 保证 [0, num_segs) 内数据已完全写入。
    // 裸指针访问消除了 shared_mutex 读锁争用导致的写线程饥饿。
    const DiskSegment* segs = mmap_.as<DiskSegment>();
    
    size_t lo = 0, hi = num_segs;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (segs[mid].start_key <= key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    
    if (lo == 0) {
        return {0, static_cast<size_t>(config_.epsilon) + 1};
    }
    
    const DiskSegment& seg = segs[lo - 1];
    
    double dx = static_cast<double>(key - seg.start_key);
    double predicted = seg.slope * dx + seg.intercept;
    
    size_t pred_pos = (predicted > 0) ? static_cast<size_t>(predicted) : 0;
    size_t err = static_cast<size_t>(config_.epsilon) + 1;
    
    return {pred_pos, err};
}

size_t SegmentedModel::segment_count() const {
    return segment_count_.load(std::memory_order_acquire);
}

size_t SegmentedModel::get_heap_memory_bytes() const {
    // Only the PLA build-state buffer lives on the heap.
    return state_.buffer.capacity() * sizeof(std::pair<KeyType, uint64_t>);
}

} // namespace rtlex::model
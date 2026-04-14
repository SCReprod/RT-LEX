#include "common/segmented_file.hpp"
#include <filesystem>
#include <cstring>
#include <mutex>

namespace rtlex::common {

SegmentedFile::SegmentedFile(const std::string& base_path, size_t segment_size)
    : base_path_(base_path), segment_size_(segment_size) {
    
    // 恢复已有段
    size_t idx = 0;
    while (std::filesystem::exists(get_segment_path(idx))) {
        open_segment(idx);
        idx++;
    }

    // 如果是全新文件，初始化第一个段
    if (segments_.empty()) {
        open_segment(0);
    }
}

SegmentedFile::~SegmentedFile() {
    sync();
}

void SegmentedFile::open_segment(size_t index) {
    std::string path = get_segment_path(index);
    
    auto seg = std::make_unique<MMapFile>(path, segment_size_, true);
    
    if (seg->capacity() < segment_size_) {
        seg->resize(segment_size_);
    }
    
    segments_.push_back(std::move(seg));
    total_virtual_size_ = segments_.size() * segment_size_;
}

std::string SegmentedFile::get_segment_path(size_t index) const {
    return base_path_ + "." + std::to_string(index);
}

std::pair<void*, uint64_t> SegmentedFile::allocate(size_t size) {
    if (size > segment_size_) {
        throw std::runtime_error("Item size too large for segment");
    }

    // 1. 乐观读取 (Shared Lock)
    {
        std::shared_lock<std::shared_mutex> read_lock(mutex_);
        if (!segments_.empty()) {
            MMapFile* current = segments_.back().get();
            size_t current_idx = segments_.size() - 1;
            size_t used = current->bytes_written();
            
            if (used + size <= segment_size_) {
                uint64_t global_offset = current_idx * segment_size_ + used;
                current->advance_write_pos(size);
                void* ptr = static_cast<uint8_t*>(current->data()) + used;
                return {ptr, global_offset};
            }
        }
    } 

    // 2. 切换新段 (Unique Lock)
    std::unique_lock<std::shared_mutex> write_lock(mutex_);
    
    // Double Check
    if (!segments_.empty()) {
        MMapFile* current = segments_.back().get();
        size_t current_idx = segments_.size() - 1;
        size_t used = current->bytes_written();

        if (used + size <= segment_size_) {
             uint64_t global_offset = current_idx * segment_size_ + used;
             current->advance_write_pos(size);
             void* ptr = static_cast<uint8_t*>(current->data()) + used;
             return {ptr, global_offset};
        }
    }

    // 开新段
    open_segment(segments_.size()); 
    
    size_t current_idx = segments_.size() - 1;
    MMapFile* next = segments_.back().get();
    uint64_t global_offset = current_idx * segment_size_; 
    
    next->advance_write_pos(size);
    void* ptr = static_cast<uint8_t*>(next->data()) + 0; 
    
    return {ptr, global_offset};
}

void* SegmentedFile::get_address(uint64_t global_offset) const {
    size_t seg_idx = global_offset / segment_size_;
    size_t seg_off = global_offset % segment_size_;

    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (seg_idx >= segments_.size()) return nullptr;
    
    return static_cast<uint8_t*>(segments_[seg_idx]->data()) + seg_off;
}

void SegmentedFile::sync() {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (auto& seg : segments_) {
        seg->sync();
    }
}

} // namespace rtlex::common
#pragma once
#include <string>
#include <vector>
#include <memory>
#include <shared_mutex>
#include "common/mmap_file.hpp"

namespace rtlex::common {

class SegmentedFile {
public:
    // 默认每个分段 64MB
    static constexpr size_t DEFAULT_SEGMENT_SIZE = 64 * 1024 * 1024;

    SegmentedFile(const std::string& base_path, size_t segment_size = DEFAULT_SEGMENT_SIZE);
    ~SegmentedFile();

    // 核心分配接口：请求 size 大小的连续空间
    // 返回：{内存指针, 全局偏移量}
    // 保证：返回的内存是连续的。如果跨段，会自动切段并填充旧段。
    std::pair<void*, uint64_t> allocate(size_t size);

    // 将全局偏移量转换为内存指针
    void* get_address(uint64_t global_offset) const;

    size_t size() const { return total_virtual_size_; }
    void sync();

private:
    void open_segment(size_t index);
    std::string get_segment_path(size_t index) const;

    std::string base_path_;
    size_t segment_size_;
    
    // 使用指针数组，扩容 vector 时指针不失效，读线程安全
    std::vector<std::unique_ptr<MMapFile>> segments_;
    
    // 保护 segments_ vector 的读写锁
    mutable std::shared_mutex mutex_;
    
    uint64_t total_virtual_size_ = 0; 
};

} // namespace rtlex::common
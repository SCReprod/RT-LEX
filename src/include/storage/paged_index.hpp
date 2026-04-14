#pragma once

#include "common/mmap_file.hpp"
#include "storage/sliding_window.hpp"
#include <memory>
#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <functional>

namespace rtlex::storage {

struct PageHeader {
    uint64_t start_key;           
    int64_t start_delta;          
    uint32_t item_count;          
    uint32_t compressed_size;     
    uint64_t checksum;            
    uint64_t global_start_idx;
    
    uint64_t compute_checksum() const;
};

class PagedIndex {
public:
    struct Config {
        size_t page_size = 4096;          
        bool use_pointers = true;         
        size_t pointer_size = 8;          
        size_t flush_threshold = 512;
        size_t initial_capacity = 1 * 1024 * 1024;
    };
    
    PagedIndex(const std::string& pck_path, const std::string& ptr_path);
    PagedIndex(const std::string& pck_path, const std::string& ptr_path, const Config& config);
    
    ~PagedIndex();
    
    PagedIndex(const PagedIndex&) = delete;
    PagedIndex& operator=(const PagedIndex&) = delete;

    void append(uint64_t key, uint64_t pointer);
    void flush();
    void publish_active_snapshot();
    
    uint64_t search(uint64_t approx_idx, uint64_t target_key, uint32_t error_bound) const;
    
    void scan(uint64_t start_key, uint64_t end_key, 
              std::function<bool(uint64_t key, uint64_t val)> callback) const;
    
    uint64_t size() const { return total_items_.load(std::memory_order_acquire); }
    
    struct Stats {
        size_t page_count = 0;
        size_t total_compressed_bytes = 0;
        size_t active_page_items = 0;
    };
    Stats get_stats() const;

    /// Return heap-allocated (non-mmap) memory in bytes.
    size_t get_heap_memory_bytes() const;

private:
    struct PageDirectoryEntry {
        uint64_t file_offset;
        uint64_t ptr_file_offset;
        uint64_t global_start_idx;
        uint64_t start_key;
        uint32_t item_count;
        uint32_t compressed_size;
    };

    struct ActivePage {
        std::vector<uint64_t> keys;
        std::vector<uint64_t> pointers;
        
        void clear() { 
            keys.clear(); 
            pointers.clear(); 
        }
        
        bool should_flush(size_t limit) const { 
            return keys.size() >= limit; 
        }
    };

    // 用于读取的 Active Page 快照
    struct ActivePageSnapshot {
        std::vector<uint64_t> keys;
        std::vector<uint64_t> pointers;
        uint64_t base_idx;  // total_items at snapshot time
    };

    std::unique_ptr<common::MMapFile> pck_file_;
    std::unique_ptr<common::MMapFile> ptr_file_;
    
    Config config_;
    
    // === 写侧状态 (仅 writer 访问) ===
    ActivePage active_page_;
    
    // page_directory_ 是 append-only 的。
    // 预分配足够容量保证 push_back 不会 realloc，
    // 读线程通过 published_page_count_ 原子量界定安全读范围 [0, count)，
    // 无需任何锁或 shared_ptr 快照。
    static constexpr size_t MAX_PAGE_DIRECTORY_CAPACITY = 1 << 20; // 1M entries
    std::vector<PageDirectoryEntry> page_directory_;
    
    // === 共享状态 ===
    std::atomic<uint64_t> total_items_{0};
    
    // Active Page 快照 - 使用 std::atomic_load/store 实现无锁 RCU 读取
    std::shared_ptr<ActivePageSnapshot> active_snapshot_;
    
    // 已发布的 page count (只有当 page 完全写入后才更新)
    // 读者通过 checksum 验证数据完整性
    std::atomic<size_t> published_page_count_{0};

    void flush_active_page();
    void recover_from_file();
    
    void load_page_into_window(size_t page_idx, SlidingWindow& window) const;
    void load_page_into_window_from_entry(const PageDirectoryEntry& entry, SlidingWindow& window) const;
    
    // 获取目录条目的安全访问
    PageDirectoryEntry get_directory_entry(size_t idx) const;
};

} // namespace rtlex::storage
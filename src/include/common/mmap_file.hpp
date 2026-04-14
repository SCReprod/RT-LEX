#pragma once
#include <string>
#include <cstdint>
#include <cstddef>
#include <atomic>
#include <shared_mutex>

namespace rtlex::common {

struct MMapConfig {
    size_t initial_allocation_size = 1 * 1024 * 1024;  // 1MB
    size_t max_prealloc_size = 64 * 1024 * 1024;       
    double growth_factor = 2.0;
};

class MMapFile {
public:
    static void set_global_config(const MMapConfig& config);
    static MMapConfig get_global_config();

    MMapFile(const std::string& path, size_t initial_capacity, bool create_if_missing);
    MMapFile(const std::string& path, bool create_if_missing = false);
    
    ~MMapFile();

    MMapFile(const MMapFile&) = delete;
    MMapFile& operator=(const MMapFile&) = delete;

    // ====== 写操作 (需要外部保证单 writer) ======
    void append(const void* data, size_t size);
    void advance_write_pos(size_t n);
    void resize(size_t new_capacity);
    
    // ====== 安全读访问 (返回锁保护的指针) ======
    // 调用者必须在使用指针期间保持锁
    class ReadGuard {
    public:
        ReadGuard(const MMapFile& file) : lock_(file.rw_mutex_), ptr_(file.mapped_ptr_) {}
        const void* data() const { return ptr_; }
        template<typename T> const T* as() const { return static_cast<const T*>(ptr_); }
    private:
        std::shared_lock<std::shared_mutex> lock_;
        void* ptr_;
    };
    
    ReadGuard read_lock() const { return ReadGuard(*this); }
    
    // ====== 快速访问 (用于单线程场景或已有外部同步) ======
    template<typename T = uint8_t>
    const T* as() const { return static_cast<const T*>(mapped_ptr_); }
    
    template<typename T = uint8_t>
    T* as_writable() { return static_cast<T*>(mapped_ptr_); }
    
    const void* data() const { return mapped_ptr_; }
    void* data() { return mapped_ptr_; }
    
    // ====== 原子读取 (多线程安全) ======
    size_t bytes_written() const { return write_pos_.load(std::memory_order_acquire); }
    size_t capacity() const { return capacity_.load(std::memory_order_acquire); }
    
    void sync(bool async = true);
    
    // ====== 获取底层锁 (高级用法) ======
    std::shared_mutex& mutex() const { return rw_mutex_; }

private:
    void ensure_capacity(size_t required_size);
    void expand_mapping(size_t new_capacity);

    static MMapConfig global_config_;

    int fd_;
    void* mapped_ptr_;
    std::atomic<size_t> capacity_;
    std::atomic<size_t> write_pos_;
    
    mutable std::shared_mutex rw_mutex_;  // 保护 mapped_ptr_ 在 expand 时的安全
};

} // namespace rtlex::common
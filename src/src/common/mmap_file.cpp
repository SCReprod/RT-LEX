#include "common/mmap_file.hpp"
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdexcept>
#include <cstring>
#include <algorithm>
#include <cerrno>
#include <mutex>

namespace rtlex::common {

MMapConfig MMapFile::global_config_ = {
    .initial_allocation_size = 1 * 1024 * 1024,
    .max_prealloc_size = 64 * 1024 * 1024,
    .growth_factor = 2.0
};

void MMapFile::set_global_config(const MMapConfig& config) {
    global_config_ = config;
}

MMapConfig MMapFile::get_global_config() {
    return global_config_;
}

MMapFile::MMapFile(const std::string& path, bool create_if_missing)
    : MMapFile(path, 0, create_if_missing) {}

MMapFile::MMapFile(const std::string& path, size_t initial_capacity, bool create_if_missing) 
    : fd_(-1), mapped_ptr_(nullptr), capacity_(0), write_pos_(0) {
    
    int flags = O_RDWR;
    if (create_if_missing) flags |= O_CREAT;
    
    fd_ = open(path.c_str(), flags, 0644);
    if (fd_ == -1) {
        throw std::runtime_error("Failed to open file: " + path + " | Error: " + std::strerror(errno));
    }

    size_t file_size = lseek(fd_, 0, SEEK_END);

    size_t cap;
    size_t wpos;
    
    if (file_size == 0) {
        cap = (initial_capacity > 0) ? initial_capacity : global_config_.initial_allocation_size;
        wpos = 0;
        
        if (ftruncate(fd_, cap) == -1) {
            close(fd_);
            throw std::runtime_error("ftruncate init failed: " + std::string(std::strerror(errno)));
        }
    } else {
        wpos = file_size;
        size_t target_cap = (initial_capacity > 0) ? initial_capacity : global_config_.initial_allocation_size;
        cap = std::max(file_size, target_cap);
        
        if (file_size < cap) {
            ftruncate(fd_, cap);
        }
    }

    void* ptr = mmap(nullptr, cap, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
    if (ptr == MAP_FAILED) {
        close(fd_);
        throw std::runtime_error("mmap failed: " + std::string(std::strerror(errno)));
    }

    mapped_ptr_ = ptr;
    capacity_.store(cap, std::memory_order_release);
    write_pos_.store(wpos, std::memory_order_release);
    
    madvise(ptr, cap, MADV_SEQUENTIAL);
}

MMapFile::~MMapFile() {
    size_t cap = capacity_.load(std::memory_order_relaxed);
    size_t wpos = write_pos_.load(std::memory_order_relaxed);
    
    if (mapped_ptr_ && mapped_ptr_ != MAP_FAILED) {
        munmap(mapped_ptr_, cap);
    }
    if (fd_ != -1) {
        if (wpos > 0 && wpos < cap) {
            ftruncate(fd_, wpos);
        }
        close(fd_);
    }
}

void MMapFile::sync(bool async) {
    std::shared_lock lock(rw_mutex_);
    size_t wpos = write_pos_.load(std::memory_order_acquire);
    if (mapped_ptr_ && mapped_ptr_ != MAP_FAILED && wpos > 0) {
        msync(mapped_ptr_, wpos, async ? MS_ASYNC : MS_SYNC);
    }
}

void MMapFile::resize(size_t new_capacity) {
    size_t cap = capacity_.load(std::memory_order_relaxed);
    if (new_capacity > cap) {
        expand_mapping(new_capacity);
    }
}

void MMapFile::ensure_capacity(size_t required_size) {
    size_t wpos = write_pos_.load(std::memory_order_relaxed);
    size_t cap = capacity_.load(std::memory_order_relaxed);
    
    if (wpos + required_size > cap) {
        size_t new_cap = static_cast<size_t>(cap * global_config_.growth_factor);
        while (wpos + required_size > new_cap) {
            new_cap = static_cast<size_t>(new_cap * global_config_.growth_factor);
        }
        expand_mapping(new_cap);
    }
}

void MMapFile::expand_mapping(size_t new_capacity) {
    // 获取写锁，阻止所有读者
    std::unique_lock lock(rw_mutex_);
    
    size_t old_cap = capacity_.load(std::memory_order_relaxed);
    
    // Double-check
    if (new_capacity <= old_cap) return;
    
    if (ftruncate(fd_, new_capacity) == -1) {
        throw std::runtime_error("Expand ftruncate failed: " + std::string(std::strerror(errno)));
    }
    
    // 使用 mremap 扩展
    void* new_ptr = mremap(mapped_ptr_, old_cap, new_capacity, MREMAP_MAYMOVE);
    if (new_ptr == MAP_FAILED) {
        throw std::runtime_error("mremap failed: " + std::string(std::strerror(errno)));
    }
    
    mapped_ptr_ = new_ptr;
    capacity_.store(new_capacity, std::memory_order_release);
    
    madvise(new_ptr, new_capacity, MADV_SEQUENTIAL);
}

void MMapFile::append(const void* data, size_t size) {
    ensure_capacity(size);
    
    // append 操作不需要持有读锁，因为我们假设单 writer
    // 且 ensure_capacity 已经在扩容时获取了写锁
    size_t wpos = write_pos_.load(std::memory_order_relaxed);
    std::memcpy(static_cast<uint8_t*>(mapped_ptr_) + wpos, data, size);
    write_pos_.store(wpos + size, std::memory_order_release);
}

void MMapFile::advance_write_pos(size_t n) {
    ensure_capacity(n);
    write_pos_.fetch_add(n, std::memory_order_release);
}

} // namespace rtlex::common
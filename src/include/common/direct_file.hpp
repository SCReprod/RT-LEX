#pragma once
#include <string>
#include <cstdint>
#include <cstddef>
#include <atomic>
#include <mutex>

namespace rtlex::common {

/**
 * @brief 直接 I/O 文件，使用 write/pread 而非 mmap
 * 
 * 优势：写入的数据不计入进程 RSS，适合边缘设备
 * 用于：.scd (Raw Data) 文件
 */
class DirectFile {
public:
    DirectFile(const std::string& path, bool create_if_missing = false);
    ~DirectFile();

    DirectFile(const DirectFile&) = delete;
    DirectFile& operator=(const DirectFile&) = delete;

    // 追加写入，返回写入前的 offset
    uint64_t append(const void* data, size_t size);
    
    // 随机读取
    ssize_t read_at(void* buf, size_t size, uint64_t offset) const;
    
    // 获取已写入的字节数
    size_t bytes_written() const { return write_pos_.load(std::memory_order_acquire); }
    
    // 同步到磁盘
    void sync(bool async = true);

private:
    int fd_;
    std::atomic<size_t> write_pos_;
    mutable std::mutex write_mutex_;  // 保护写操作
};

} // namespace rtlex::common
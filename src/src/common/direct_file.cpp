#include "common/direct_file.hpp"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdexcept>
#include <cstring>
#include <cerrno>

namespace rtlex::common {

DirectFile::DirectFile(const std::string& path, bool create_if_missing)
    : fd_(-1), write_pos_(0) {
    
    int flags = O_RDWR;
    if (create_if_missing) flags |= O_CREAT;
    
    fd_ = open(path.c_str(), flags, 0644);
    if (fd_ == -1) {
        throw std::runtime_error("Failed to open file: " + path + " | Error: " + std::strerror(errno));
    }
    
    // 获取当前文件大小
    struct stat st;
    if (fstat(fd_, &st) == 0) {
        write_pos_.store(static_cast<size_t>(st.st_size), std::memory_order_release);
    }
}

DirectFile::~DirectFile() {
    if (fd_ != -1) {
        sync(false);
        close(fd_);
    }
}

uint64_t DirectFile::append(const void* data, size_t size) {
    std::lock_guard<std::mutex> lock(write_mutex_);
    
    uint64_t offset = write_pos_.load(std::memory_order_relaxed);
    
    // 定位到文件末尾并写入
    ssize_t written = pwrite(fd_, data, size, offset);
    if (written < 0 || static_cast<size_t>(written) != size) {
        throw std::runtime_error("pwrite failed: " + std::string(std::strerror(errno)));
    }
    
    write_pos_.store(offset + size, std::memory_order_release);
    return offset;
}

ssize_t DirectFile::read_at(void* buf, size_t size, uint64_t offset) const {
    // pread 是线程安全的，不需要锁
    return pread(fd_, buf, size, offset);
}

void DirectFile::sync(bool async) {
    if (fd_ != -1) {
        if (async) {
            fdatasync(fd_);
        } else {
            fsync(fd_);
        }
    }
}

} // namespace rtlex::common
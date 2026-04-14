#pragma once
#include <string>
#include <vector>
#include <optional>
#include <mutex>
#include "common/direct_file.hpp"
#include "common/constants.hpp"

namespace rtlex::storage {

// 注意：不要使用 packed，保持 16 字节对齐与 topic_manager 一致
struct RecordHeader {
    uint8_t op;
    uint8_t reserved[7];  // 显式 padding
    uint64_t timestamp;
};

static_assert(sizeof(RecordHeader) == 16, "RecordHeader must be 16 bytes");

struct Message {
    uint64_t timestamp;
    std::vector<uint8_t> data;
};

class RawDataLog {
public:
    explicit RawDataLog(const std::string& path, std::optional<size_t> fixed_data_size = std::nullopt);
    ~RawDataLog();

    RawDataLog(const RawDataLog&) = delete;
    RawDataLog& operator=(const RawDataLog&) = delete;

    uint64_t append(uint64_t timestamp, const void* data, size_t size);
    std::optional<Message> read(uint64_t offset) const;
    size_t size() const;
    std::optional<size_t> get_record_stride() const;

private:
    common::DirectFile file_;
    std::optional<size_t> fixed_data_size_;
};

} // namespace rtlex::storage
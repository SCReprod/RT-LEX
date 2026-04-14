#pragma once
#include <string>
#include <memory>
#include <vector>
#include <optional>
#include "core/topic_manager.hpp"

namespace rtlex {

enum class BagMode {
    Write,
    Read,
    Append
};

class Bag {
public:
    Bag();
    ~Bag();

    void open(const std::string& path, BagMode mode = BagMode::Read);
    void close();

    // [NEW] 注册 Topic 属性接口
    void register_topic(const std::string& topic, bool is_fixed_length, uint32_t fixed_size = 0);

    void write(const std::string& topic, uint64_t timestamp, const void* data, size_t size);
    void write(const std::string& topic, uint64_t timestamp, const std::vector<uint8_t>& data);

    std::optional<storage::Message> read_at(const std::string& topic, uint64_t timestamp);
    std::vector<storage::Message> read_messages(const std::string& topic, uint64_t start_ts, uint64_t end_ts);

    /// Return heap-allocated metadata memory in bytes (excludes mmap'd data files).
    size_t get_memory_usage_bytes() const;

private:
    std::unique_ptr<core::TopicManager> manager_;
    std::string path_;
    BagMode mode_;
    bool is_open_ = false;
};

} // namespace rtlex
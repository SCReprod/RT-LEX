#pragma once
// ---------------------------------------------------------------------------
// StorageBackend — abstract interface for underlying storage engines.
// Identical API to the single-agent benchmark for backend compatibility.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace multi_slam {

struct StorageMessage {
    uint64_t timestamp;
    std::vector<uint8_t> data;
};

class StorageBackend {
public:
    virtual ~StorageBackend() = default;

    virtual void open(const std::string& path) = 0;
    virtual void register_topic(const std::string& topic,
                                bool is_fixed, uint32_t fixed_size = 0) = 0;
    virtual void write(const std::string& topic, uint64_t timestamp,
                       const uint8_t* data, size_t size) = 0;
    virtual std::vector<StorageMessage> range_query(
        const std::string& topic, uint64_t start_ts, uint64_t end_ts) = 0;
    virtual void close() = 0;
    virtual bool is_open() const = 0;
    virtual std::string name() const = 0;

    /// Return the application-level memory footprint in bytes, excluding
    /// OS page-cache and process overhead.  Backends that are pure
    /// pass-through to the filesystem may return 0.
    virtual size_t get_memory_usage_bytes() const = 0;
};

/// Factory: create a StorageBackend from a name string.
std::unique_ptr<StorageBackend> create_storage_backend(const std::string& backend_name);

}  // namespace multi_slam

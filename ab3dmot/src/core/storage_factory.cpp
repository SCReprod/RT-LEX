#include "core/storage_backend.hpp"
#include "backends/memory_backend.hpp"
#include "backends/rtlex_backend.hpp"
#include "backends/rocksdb_backend.hpp"
#include "backends/mcap_backend.hpp"
#include "backends/rosbag_backend.hpp"
#include "backends/rosfs_backend.hpp"
#include "backends/sqlite_backend.hpp"
#include <stdexcept>

namespace ab3dmot_bench {

std::unique_ptr<StorageBackend> create_storage_backend(const std::string& name) {
    if (name == "memory")  return std::make_unique<MemoryBackend>();
    if (name == "rtlex")   return std::make_unique<RtlexBackend>();
    if (name == "rocksdb") return std::make_unique<RocksdbBackend>();
    if (name == "mcap")    return std::make_unique<McapBackend>();
    if (name == "rosbag")  return std::make_unique<RosbagBackend>();
    if (name == "rosfs")   return std::make_unique<RosfsBackend>();
    if (name == "sqlite")  return std::make_unique<SqliteBackend>();
    throw std::runtime_error("Unknown backend: " + name);
}

}  // namespace ab3dmot_bench

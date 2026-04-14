#include "engine/engine_factory.hpp"

// 包含所有 wrapper（相对 src/engine 目录）
#include "../wrappers/wrapper_rtlex.cpp"
#include "../wrappers/wrapper_rocksdb.cpp"
#include "../wrappers/wrapper_mcap.cpp"
#include "../wrappers/wrapper_rosfs.cpp"
#include "../wrappers/wrapper_sqlite.cpp"
#ifdef HAVE_ROSBAG
#include "../wrappers/wrapper_rosbag.cpp"
#endif

namespace rtlex_bench {

std::unique_ptr<StorageEngine> EngineFactory::create(const std::string& name) {
    if (name == "rtlex") {
        return std::make_unique<RTLexEngine>();
    } else if (name == "rocksdb") {
        return std::make_unique<RocksDBEngine>();
    } else if (name == "mcap") {
        return std::make_unique<McapEngine>();
    } else if (name == "rosfs") {
        return std::make_unique<RosfsEngine>();
    } else if (name == "sqlite") {
        return std::make_unique<SQLiteEngine>();
#ifdef HAVE_ROSBAG
    } else if (name == "rosbag") {
        return std::make_unique<RosbagEngine>();
#endif
    }
    
    throw std::runtime_error("Unknown engine: " + name);
}

std::vector<std::string> EngineFactory::available_engines() {
    std::vector<std::string> engines = {"rtlex", "rocksdb", "mcap", "rosfs", "sqlite"};
#ifdef HAVE_ROSBAG
    engines.push_back("rosbag");
#endif
    return engines;
}

bool EngineFactory::is_multi_topic_engine(const std::string& name) {
    // 只有 RT-LEX 使用多 topic 架构（每个 topic 独立存储和线程）
    return (name == "rtlex");
}

}  // namespace rtlex_bench
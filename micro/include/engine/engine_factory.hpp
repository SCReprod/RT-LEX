#pragma once

#include "storage_engine.hpp"
#include <memory>
#include <string>

namespace rtlex_bench {

class EngineFactory {
public:
    static std::unique_ptr<StorageEngine> create(const std::string& name);
    
    static std::vector<std::string> available_engines();
    
    static bool is_multi_topic_engine(const std::string& name);
};

}  // namespace rtlex_bench
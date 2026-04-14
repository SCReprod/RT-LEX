#pragma once
#include <string>
#include <vector>
#include <map>
#include <shared_mutex>
#include "common/constants.hpp"

namespace rtlex::core {

struct TopicMetadata {
    std::string name;
    uint64_t message_count = 0;
    uint64_t start_time = UINT64_MAX;
    uint64_t end_time = 0;
    
    // [NEW] 支持定长/变长区分
    bool is_fixed_length = false; 
    uint32_t fixed_record_size = 0; // 仅当 is_fixed_length=true 时有效

    void update(uint64_t timestamp) {
        message_count++;
        if (timestamp < start_time) start_time = timestamp;
        if (timestamp > end_time) end_time = timestamp;
    }
};

class MetadataManager {
public:
    explicit MetadataManager(const std::string& workspace_path);
    ~MetadataManager();

    void update_topic(const std::string& name, uint64_t timestamp);
    
    // [NEW] 注册 Topic 属性
    void register_topic(const std::string& name, bool is_fixed, uint32_t size);

    void save();
    void load();
    
    bool has_topic(const std::string& name) const;
    TopicMetadata get_metadata(const std::string& name) const;

private:
    std::string workspace_path_;
    std::map<std::string, TopicMetadata> topics_;
    mutable std::shared_mutex mutex_;
};

} // namespace rtlex::core
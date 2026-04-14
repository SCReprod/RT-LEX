#pragma once
#include <string>
#include <unordered_map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <optional>
#include <vector>
#include <atomic>
#include "storage/paged_index.hpp"
#include "model/segmented_model.hpp"
#include "storage/raw_data_log.hpp"
#include "core/backend_metadata.hpp"

namespace rtlex::core {

struct TopicConfig {
    double model_epsilon = 8.0;
    size_t page_flush_threshold = 512;
    size_t initial_capacity = 1024 * 1024;
};

struct TopicContext {
    std::string name;
    
    bool is_fixed_length = false;
    uint32_t fixed_size = 0;

    std::unique_ptr<model::SegmentedModel> model;
    std::unique_ptr<storage::PagedIndex> index;
    std::unique_ptr<storage::RawDataLog> scd; 
    
    std::atomic<uint64_t> current_msg_count{0};
};

class TopicManager {
public:
    explicit TopicManager(const std::string& workspace_root);
    explicit TopicManager(const std::string& workspace_root, const TopicConfig& config);
    ~TopicManager();

    void register_topic(const std::string& name, bool is_fixed, uint32_t size);

    void append(const std::string& topic_name, uint64_t timestamp, const void* data, size_t size);
    
    std::optional<storage::Message> read_message(const std::string& topic_name, uint64_t timestamp);
    std::vector<storage::Message> read_messages(const std::string& topic_name, uint64_t start_ts, uint64_t end_ts);
    uint64_t search(const std::string& topic_name, uint64_t timestamp);

    /// Return total heap-allocated metadata memory across all topics (bytes).
    /// Excludes mmap'd payload/index files — only counts in-process control structures.
    size_t get_memory_usage_bytes() const;

private:
    std::string root_dir_;
    TopicConfig config_;
    std::unordered_map<std::string, std::unique_ptr<TopicContext>> topics_;
    std::unique_ptr<MetadataManager> metadata_mgr_;
    
    // 使用读写锁替代排他锁，允许多读单写
    mutable std::shared_mutex map_mutex_;

    TopicContext* get_or_create_topic(const std::string& topic_name);
    
    uint64_t compute_physical_offset(const TopicContext* ctx, uint64_t logical_index) const;
};

} // namespace rtlex::core
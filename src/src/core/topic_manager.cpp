#include "core/topic_manager.hpp"
#include <filesystem>

namespace fs = std::filesystem;

namespace rtlex::core {

static constexpr size_t FIXED_HEADER_SIZE = 16;
static constexpr size_t VARIABLE_HEADER_SIZE = 4 + 16 + 4;

TopicManager::TopicManager(const std::string& workspace_root) 
    : TopicManager(workspace_root, TopicConfig{}) {}

TopicManager::TopicManager(const std::string& workspace_root, const TopicConfig& config) 
    : root_dir_(workspace_root), config_(config) {
    
        if (const char* env_eb = std::getenv("RTLEX_ERROR_BOUND")) {
            config_.model_epsilon = std::stod(env_eb);
        }
        config_ = config;
    
        if (!fs::exists(root_dir_)) {
        fs::create_directories(root_dir_);
    }
    metadata_mgr_ = std::make_unique<MetadataManager>(root_dir_);
}

TopicManager::~TopicManager() {
    for (auto& [name, ctx] : topics_) {
        if (ctx->index) ctx->index->flush();
        if (ctx->model) ctx->model->flush();
    }
    topics_.clear();
    metadata_mgr_.reset();
}

void TopicManager::register_topic(const std::string& name, bool is_fixed, uint32_t size) {
    std::unique_lock<std::shared_mutex> lock(map_mutex_);
    metadata_mgr_->register_topic(name, is_fixed, size);
}

TopicContext* TopicManager::get_or_create_topic(const std::string& topic_name) {
    // 先尝试用共享锁读取
    {
        std::shared_lock<std::shared_mutex> read_lock(map_mutex_);
        auto it = topics_.find(topic_name);
        if (it != topics_.end()) {
            return it->second.get();
        }
    }
    
    // 需要创建新 topic，使用排他锁
    std::unique_lock<std::shared_mutex> write_lock(map_mutex_);
    
    // Double-check: 可能其他线程已经创建了
    auto it = topics_.find(topic_name);
    if (it != topics_.end()) {
        return it->second.get();
    }

    auto ctx = std::make_unique<TopicContext>();
    ctx->name = topic_name;

    bool use_pointers = true;
    
    if (metadata_mgr_->has_topic(topic_name)) {
        const auto& meta = metadata_mgr_->get_metadata(topic_name);
        ctx->is_fixed_length = meta.is_fixed_length;
        ctx->fixed_size = meta.fixed_record_size;
        
        if (ctx->is_fixed_length) {
            use_pointers = false;
        }
    }

    fs::path topic_dir = fs::path(root_dir_) / topic_name;
    if (!fs::exists(topic_dir)) {
        fs::create_directories(topic_dir);
    }

    model::ModelConfig model_config;
    model_config.epsilon = config_.model_epsilon;
    ctx->model = std::make_unique<model::SegmentedModel>(
        (topic_dir / ".model").string(), 
        model_config
    );

    storage::PagedIndex::Config idx_config;
    idx_config.use_pointers = use_pointers;
    idx_config.flush_threshold = config_.page_flush_threshold;
    idx_config.initial_capacity = config_.initial_capacity;

    ctx->index = std::make_unique<storage::PagedIndex>(
        (topic_dir / ".pck").string(),
        (topic_dir / ".ptr").string(),
        idx_config
    );

    std::optional<size_t> fixed_size_opt;
    if (ctx->is_fixed_length) {
        fixed_size_opt = ctx->fixed_size;
    }
    ctx->scd = std::make_unique<storage::RawDataLog>(
        (topic_dir / ".scd").string(),
        fixed_size_opt
    );

    TopicContext* ptr = ctx.get();
    topics_[topic_name] = std::move(ctx);
    return ptr;
}

uint64_t TopicManager::compute_physical_offset(const TopicContext* ctx, uint64_t logical_index) const {
    if (ctx->is_fixed_length) {
        size_t stride = FIXED_HEADER_SIZE + ctx->fixed_size;
        return logical_index * stride;
    }
    return logical_index;
}

void TopicManager::append(const std::string& topic_name, uint64_t timestamp, const void* data, size_t size) {
    TopicContext* ctx = get_or_create_topic(topic_name);
    
    if (ctx->is_fixed_length && size != ctx->fixed_size) {
        throw std::runtime_error("Size mismatch for fixed-length topic: " + topic_name);
    }

    uint64_t data_offset = ctx->scd->append(timestamp, data, size);
    
    uint64_t msg_idx = ctx->current_msg_count.load(std::memory_order_relaxed);
    if (ctx->is_fixed_length) {
        ctx->index->append(timestamp, 0);
    } else {
        ctx->index->append(timestamp, data_offset);
    }

    ctx->model->append(timestamp, msg_idx);
    
    ctx->current_msg_count.fetch_add(1, std::memory_order_release);
    
    metadata_mgr_->update_topic(topic_name, timestamp);
}

std::optional<storage::Message> TopicManager::read_message(const std::string& topic_name, uint64_t timestamp) {
    TopicContext* ctx = nullptr;
    {
        // 使用共享锁进行读操作
        std::shared_lock<std::shared_mutex> lock(map_mutex_);
        auto it = topics_.find(topic_name);
        if (it != topics_.end()) {
            ctx = it->second.get();
        }
    }

    if (!ctx) {
        if (metadata_mgr_->has_topic(topic_name)) {
            ctx = get_or_create_topic(topic_name);
        } else {
            return std::nullopt;
        }
    }

    auto [pred_idx, error] = ctx->model->predict(timestamp);
    
    uint64_t search_result = ctx->index->search(pred_idx, timestamp, static_cast<uint32_t>(error));
    
    uint64_t physical_offset = compute_physical_offset(ctx, search_result);
    
    if (physical_offset == 0 && ctx->scd->size() == 0) {
        return std::nullopt;
    }
    
    auto msg = ctx->scd->read(physical_offset);
    
    if (msg && msg->timestamp < timestamp) {
        return std::nullopt;
    }

    return msg;
}

std::vector<storage::Message> TopicManager::read_messages(const std::string& topic_name, uint64_t start_ts, uint64_t end_ts) {
    TopicContext* ctx = nullptr;
    {
        // 使用共享锁进行读操作
        std::shared_lock<std::shared_mutex> lock(map_mutex_);
        auto it = topics_.find(topic_name);
        if (it != topics_.end()) {
            ctx = it->second.get();
        }
    }

    if (!ctx) {
        if (metadata_mgr_->has_topic(topic_name)) {
            ctx = get_or_create_topic(topic_name);
        } else {
            return {};
        }
    }

    std::vector<storage::Message> results;

    // Ensure all buffered entries in the active page are visible to scan()
    ctx->index->publish_active_snapshot();

    ctx->index->scan(start_ts, end_ts, [&](uint64_t ts, uint64_t value) {
        (void)ts;
        uint64_t offset = compute_physical_offset(ctx, value);

        auto msg = ctx->scd->read(offset);
        if (msg && msg->timestamp >= start_ts && msg->timestamp <= end_ts) {
            results.push_back(std::move(*msg));
        }
        return true;
    });

    return results;
}

uint64_t TopicManager::search(const std::string& topic_name, uint64_t timestamp) {
    TopicContext* ctx = nullptr;
    {
        // 使用共享锁进行读操作
        std::shared_lock<std::shared_mutex> lock(map_mutex_);
        auto it = topics_.find(topic_name);
        if (it != topics_.end()) {
            ctx = it->second.get();
        }
    }
    
    if (!ctx && metadata_mgr_->has_topic(topic_name)) {
        ctx = get_or_create_topic(topic_name);
    }
    
    if (!ctx) return 0;

    auto [pred_idx, error] = ctx->model->predict(timestamp);
    return ctx->index->search(pred_idx, timestamp, static_cast<uint32_t>(error));
}

size_t TopicManager::get_memory_usage_bytes() const {
    std::shared_lock<std::shared_mutex> lock(map_mutex_);
    size_t total = 0;
    for (const auto& [name, ctx] : topics_) {
        // TopicContext struct overhead
        total += sizeof(TopicContext);
        // Index heap structures (page directory, active page buffers)
        if (ctx->index) total += ctx->index->get_heap_memory_bytes();
        // Model heap structures (PLA build-state buffer)
        if (ctx->model) total += ctx->model->get_heap_memory_bytes();
        // RawDataLog uses DirectFile (no heap buffers to count)
    }
    return total;
}

} // namespace rtlex::core
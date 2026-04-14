#include "engine/multi_topic_engine.hpp"
#include "engine/engine_factory.hpp"
#include <filesystem>
#include <algorithm>

namespace fs = std::filesystem;

namespace rtlex_bench {

namespace {
std::string sanitize_topic(const std::string& topic) {
    std::string safe = topic;
    std::replace(safe.begin(), safe.end(), '/', '_');
    return safe;
}
}

MultiTopicEngine::MultiTopicEngine(const std::string& base_path,
                                   const std::unordered_map<std::string, TopicInfo>& topic_infos)
    : base_path_(base_path) {
    fs::create_directories(base_path_);
    for (const auto& kv : topic_infos) {
        register_topic(kv.second);
    }
}

MultiTopicEngine::~MultiTopicEngine() {
    close();
}

void MultiTopicEngine::register_topic(const TopicInfo& info) {
    std::unique_lock<std::shared_mutex> lock(topics_mutex_);
    if (topics_.count(info.name)) return;

    auto ctx = std::make_unique<TopicContext>();
    ctx->info = info;

    std::string topic_path = base_path_ + "/" + sanitize_topic(info.name);
    fs::create_directories(topic_path);

    ctx->engine = EngineFactory::create("rtlex");
    ctx->engine->init(topic_path, EngineMode::Write);

    ctx->write_thread = std::thread(&MultiTopicEngine::topic_write_loop, this, ctx.get());
    topics_[info.name] = std::move(ctx);
}

void MultiTopicEngine::write_async(const Message& msg) {
    TopicContext* ctx = nullptr;
    {
        std::shared_lock<std::shared_mutex> lock(topics_mutex_);
        auto it = topics_.find(msg.topic);
        if (it == topics_.end()) return;
        ctx = it->second.get();
    }
    {
        std::lock_guard<std::mutex> qlock(ctx->queue_mutex);
        ctx->write_queue.push(msg);
    }
    ctx->queue_cv.notify_one();
}

void MultiTopicEngine::write_sync(const Message& msg) {
    StorageEngine* engine = nullptr;
    {
        std::shared_lock<std::shared_mutex> lock(topics_mutex_);
        auto it = topics_.find(msg.topic);
        if (it == topics_.end()) return;
        engine = it->second->engine.get();
    }
    engine->write(msg);
}

size_t MultiTopicEngine::range_query(const std::string& topic, uint64_t start_ts, uint64_t end_ts) {
    StorageEngine* engine = nullptr;
    {
        std::shared_lock<std::shared_mutex> lock(topics_mutex_);
        auto it = topics_.find(topic);
        if (it == topics_.end()) return 0;
        engine = it->second->engine.get();
    }
    return engine->range_query(topic, start_ts, end_ts);
}

void MultiTopicEngine::wait_all_writes() {
    std::unique_lock<std::shared_mutex> lock(topics_mutex_);
    for (auto& kv : topics_) {
        TopicContext* ctx = kv.second.get();
        {
            std::lock_guard<std::mutex> qlock(ctx->queue_mutex);
            ctx->running = false;
        }
        ctx->queue_cv.notify_one();
    }
    for (auto& kv : topics_) {
        if (kv.second->write_thread.joinable()) {
            kv.second->write_thread.join();
        }
    }
}

StorageBreakdown MultiTopicEngine::get_storage_breakdown() {
    StorageBreakdown total;
    std::shared_lock<std::shared_mutex> lock(topics_mutex_);
    for (auto& kv : topics_) {
        auto sb = kv.second->engine->get_storage_breakdown();
        total.total_bytes += sb.total_bytes;
        total.data_bytes += sb.data_bytes;
        total.index_bytes += sb.index_bytes;
        total.meta_bytes += sb.meta_bytes;
    }
    return total;
}

void MultiTopicEngine::close() {
    wait_all_writes();
    std::unique_lock<std::shared_mutex> lock(topics_mutex_);
    for (auto& kv : topics_) {
        kv.second->engine->close();
    }
    topics_.clear();
}

void MultiTopicEngine::topic_write_loop(TopicContext* ctx) {
    while (true) {
        Message msg;
        {
            std::unique_lock<std::mutex> lock(ctx->queue_mutex);
            ctx->queue_cv.wait(lock, [&]{ return !ctx->write_queue.empty() || !ctx->running.load(); });
            if (ctx->write_queue.empty()) break;
            msg = ctx->write_queue.front();
            ctx->write_queue.pop();
        }
        ctx->engine->write(msg);
    }
    ctx->engine->flush();
}

UnifiedTopicEngine::UnifiedTopicEngine(std::unique_ptr<StorageEngine> engine)
    : engine_(std::move(engine)) {}

void UnifiedTopicEngine::write(const Message& msg) {
    std::lock_guard<std::mutex> lock(write_mutex_);
    engine_->write(msg);
}

size_t UnifiedTopicEngine::range_query(const std::string& topic, uint64_t start_ts, uint64_t end_ts) {
    return engine_->range_query(topic, start_ts, end_ts);
}

StorageBreakdown UnifiedTopicEngine::get_storage_breakdown() {
    return engine_->get_storage_breakdown();
}

void UnifiedTopicEngine::close() {
    engine_->close();
}

}  // namespace rtlex_bench

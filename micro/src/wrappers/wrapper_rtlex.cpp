#include "engine/storage_engine.hpp"
#include "core/rt_lex.hpp"
#include <filesystem>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>

namespace fs = std::filesystem;

namespace rtlex_bench {

namespace {
// RT-LEX treats absolute topic paths as filesystem paths; strip leading slash to keep topics relative.
std::string normalize_topic(const std::string& topic) {
    if (!topic.empty() && topic.front() == '/') {
        return topic.substr(1);
    }
    return topic;
}
}

class RTLexEngine : public StorageEngine {
public:
    void init(const std::string& path, EngineMode mode) override {
        path_ = path;
        bag_ = std::make_unique<rtlex::Bag>();
        
        if (mode == EngineMode::Write || mode == EngineMode::ReadWrite) {
            bag_->open(path, rtlex::BagMode::Write);
        } else {
            bag_->open(path, rtlex::BagMode::Read);
        }
    }
    
    void register_topic(const std::string& topic, bool is_fixed, uint32_t fixed_size) {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        std::string key = normalize_topic(topic);
        if (registered_topics_.find(key) == registered_topics_.end()) {
            bag_->register_topic(key, is_fixed, fixed_size);
            registered_topics_[key] = is_fixed;
        }
    }
    
    void write(const Message& msg) override {
        std::string key = normalize_topic(msg.topic);
        // 快速路径：共享锁检查 topic 是否已注册
        bool need_register = false;
        {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            need_register = (registered_topics_.find(key) == registered_topics_.end());
        }
        // 慢路径：排他锁注册 topic（仅首次出现时触发）
        if (need_register) {
            std::unique_lock<std::shared_mutex> lock(mutex_);
            if (registered_topics_.find(key) == registered_topics_.end()) {
                bag_->register_topic(key, msg.is_fixed_length, msg.fixed_size);
                registered_topics_[key] = msg.is_fixed_length;
            }
        }
        
        bag_->write(key, msg.timestamp, msg.data.data(), msg.data.size());
        total_payload_bytes_.fetch_add(msg.data.size(), std::memory_order_relaxed);
    }
    
    size_t range_query(const std::string& topic, 
                       uint64_t start_ts, uint64_t end_ts) override {
        auto msgs = bag_->read_messages(normalize_topic(topic), start_ts, end_ts);
        return msgs.size();
    }
    
    StorageBreakdown get_storage_breakdown() override {
        StorageBreakdown stats;
        if (!fs::exists(path_)) return stats;
        
        for (const auto& entry : fs::recursive_directory_iterator(path_)) {
            if (fs::is_directory(entry)) continue;
            size_t fsize = fs::file_size(entry);
            
            // [修复] 将 extension() 换成 filename()
            std::string fname = entry.path().filename().string();
            
            stats.total_bytes += fsize;
            
            if (fname == ".scd") {
                stats.data_bytes += fsize;
            } else if (fname == ".model" || fname == ".pck" || fname == ".ptr") {
                stats.index_bytes += fsize;
            } else {
                stats.meta_bytes += fsize;
            }
        }
        return stats;
    }
    
    void flush() override {
        // RT-LEX 的 Bag 在 close 时自动 flush
    }
    
    void close() override {
        if (bag_) {
            bag_->close();
            bag_.reset();
        }
    }
    
    std::string name() const override { return "rtlex"; }
    
private:
    std::unique_ptr<rtlex::Bag> bag_;
    std::string path_;
    std::unordered_map<std::string, bool> registered_topics_;
    mutable std::shared_mutex mutex_;
};

}  // namespace rtlex_bench
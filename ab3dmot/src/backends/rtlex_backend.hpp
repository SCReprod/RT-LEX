#pragma once
#include "core/storage_backend.hpp"
#include "core/rt_lex.hpp"
#include <memory>
#include <shared_mutex>
#include <unordered_map>

namespace ab3dmot_bench {

class RtlexBackend : public StorageBackend {
public:
    void open(const std::string& path) override {
        path_ = path;
        bag_ = std::make_unique<rtlex::Bag>();
        bag_->open(path, rtlex::BagMode::Write);
    }

    void register_topic(const std::string& topic,
                        bool is_fixed, uint32_t fixed_size) override {
        std::string safe = sanitize(topic);
        {
            std::unique_lock<std::shared_mutex> lk(cache_mu_);
            if (topic_cache_.count(topic)) return;
            topic_cache_[topic] = safe;
        }
        bag_->register_topic(safe, is_fixed, fixed_size);
    }

    void write(const std::string& topic, uint64_t timestamp,
               const uint8_t* data, size_t size) override {
        const std::string& safe = ensure_registered(topic, size);
        bag_->write(safe, timestamp, data, size);
    }

    std::vector<StorageMessage> range_query(
        const std::string& topic, uint64_t start_ts, uint64_t end_ts) override {
        const std::string& safe = get_safe_topic(topic);
        auto msgs = bag_->read_messages(safe, start_ts, end_ts);
        std::vector<StorageMessage> out;
        out.reserve(msgs.size());
        for (auto& m : msgs)
            out.push_back({m.timestamp, std::move(m.data)});
        return out;
    }

    void close() override {
        if (bag_) { bag_->close(); bag_.reset(); }
    }
    bool is_open() const override { return bag_ != nullptr; }
    std::string name() const override { return "rtlex"; }

    size_t get_memory_usage_bytes() const override {
        if (!bag_) return 0;
        return bag_->get_memory_usage_bytes();
    }

private:
    static std::string sanitize(const std::string& t) {
        if (!t.empty() && t[0] == '/') return t.substr(1);
        return t;
    }

    // Hot path: zero-allocation topic lookup
    const std::string& get_safe_topic(const std::string& topic) const {
        std::shared_lock<std::shared_mutex> lk(cache_mu_);
        auto it = topic_cache_.find(topic);
        if (it != topic_cache_.end()) return it->second;
        lk.unlock();
        return topic;  // fallback (shouldn't happen)
    }

    // Auto-register on first write (like micro benchmark)
    const std::string& ensure_registered(const std::string& topic, size_t size) {
        {
            std::shared_lock<std::shared_mutex> lk(cache_mu_);
            auto it = topic_cache_.find(topic);
            if (it != topic_cache_.end()) return it->second;
        }
        // Slow path: first occurrence — register with RT-LEX
        std::string safe = sanitize(topic);
        std::unique_lock<std::shared_mutex> lk(cache_mu_);
        auto it = topic_cache_.find(topic);
        if (it != topic_cache_.end()) return it->second;  // raced
        bag_->register_topic(safe, /*is_fixed=*/true,
                             static_cast<uint32_t>(size));
        auto [inserted, _] = topic_cache_.emplace(topic, std::move(safe));
        return inserted->second;
    }

    std::string path_;
    std::unique_ptr<rtlex::Bag> bag_;
    std::unordered_map<std::string, std::string> topic_cache_;
    mutable std::shared_mutex cache_mu_;
};

}  // namespace ab3dmot_bench

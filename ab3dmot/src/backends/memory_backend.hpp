#pragma once
#include "core/storage_backend.hpp"
#include <map>
#include <mutex>
#include <unordered_map>

namespace ab3dmot_bench {

class MemoryBackend : public StorageBackend {
public:
    void open(const std::string& /*path*/) override { open_ = true; }

    void register_topic(const std::string& /*topic*/,
                        bool /*is_fixed*/, uint32_t /*fixed_size*/) override {}

    void write(const std::string& topic, uint64_t timestamp,
               const uint8_t* data, size_t size) override {
        std::lock_guard<std::mutex> lk(mu_);
        store_[topic].emplace(timestamp, std::vector<uint8_t>(data, data + size));
    }

    std::vector<StorageMessage> range_query(
        const std::string& topic, uint64_t start_ts, uint64_t end_ts) override {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<StorageMessage> result;
        auto it = store_.find(topic);
        if (it == store_.end()) return result;
        auto lo = it->second.lower_bound(start_ts);
        auto hi = it->second.upper_bound(end_ts);
        for (auto i = lo; i != hi; ++i)
            result.push_back({i->first, i->second});
        return result;
    }

    void close() override { open_ = false; store_.clear(); }
    bool is_open() const override { return open_; }
    std::string name() const override { return "memory"; }

    size_t get_memory_usage_bytes() const override {
        std::lock_guard<std::mutex> lk(mu_);
        size_t total = 0;
        for (auto& [topic, tmap] : store_) {
            total += topic.capacity();
            for (auto& [ts, data] : tmap)
                total += sizeof(ts) + data.capacity();
        }
        return total;
    }

private:
    bool open_ = false;
    mutable std::mutex mu_;
    std::unordered_map<std::string, std::multimap<uint64_t, std::vector<uint8_t>>> store_;
};

}  // namespace ab3dmot_bench

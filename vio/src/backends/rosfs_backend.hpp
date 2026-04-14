#pragma once
#include "core/storage_backend.hpp"
#include <rosfs/rosfs.hpp>
#include <memory>
#include <unordered_map>

namespace algo_bench {

class RosfsBackend : public StorageBackend {
public:
    void open(const std::string& path) override {
        path_ = path;
        open_ = true;
    }

    void register_topic(const std::string& /*topic*/,
                        bool /*is_fixed*/, uint32_t /*fixed_size*/) override {}

    void write(const std::string& topic, uint64_t timestamp,
               const uint8_t* data, size_t size) override {
        auto& db = get_or_create(topic);
        db.append(timestamp, std::vector<uint8_t>(data, data + size));
    }

    std::vector<StorageMessage> range_query(
        const std::string& topic, uint64_t start_ts, uint64_t end_ts) override {
        std::vector<StorageMessage> result;
        auto it = dbs_.find(topic);
        if (it == dbs_.end()) return result;
        it->second->range_query(start_ts, end_ts,
            [&](const rosfs::Record& r) -> bool {
                result.push_back({r.timestamp, r.data});
                return true;
            });
        return result;
    }

    void close() override {
        for (auto& [k, v] : dbs_) v->close();
        dbs_.clear();
        open_ = false;
    }
    bool is_open() const override { return open_; }
    std::string name() const override { return "rosfs"; }

    size_t get_memory_usage_bytes() const override {
        // ROSfs keeps index structures in memory.
        // Report the index file sizes as an approximation of in-memory overhead.
        size_t total = 0;
        for (auto& [topic, db] : dbs_) {
            auto st = db->get_stats();
            total += st.index_file_size;
        }
        return total;
    }

private:
    rosfs::ROSfsDB& get_or_create(const std::string& topic) {
        auto it = dbs_.find(topic);
        if (it != dbs_.end()) return *it->second;
        auto db = std::make_unique<rosfs::ROSfsDB>();
        // Create a subdirectory per topic to separate data files
        std::string safe = topic;
        for (auto& c : safe) if (c == '/') c = '_';
        db->open(path_ + "/" + safe);
        auto* ptr = db.get();
        dbs_[topic] = std::move(db);
        return *ptr;
    }

    std::string path_;
    bool open_ = false;
    std::unordered_map<std::string, std::unique_ptr<rosfs::ROSfsDB>> dbs_;
};

}  // namespace algo_bench

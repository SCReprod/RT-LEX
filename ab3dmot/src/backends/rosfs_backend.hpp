#pragma once
#include "core/storage_backend.hpp"
#include <rosfs/rosfs.hpp>
#include <memory>
#include <shared_mutex>
#include <unordered_map>
#ifdef __linux__
#include <cstdio>
#include <unistd.h>
#endif

namespace ab3dmot_bench {

class RosfsBackend : public StorageBackend {
public:
    void open(const std::string& path) override {
        path_ = path;
        open_ = true;
    }
    void register_topic(const std::string&, bool, uint32_t) override {}
    void write(const std::string& topic, uint64_t timestamp,
               const uint8_t* data, size_t size) override {
        auto& db = get_or_create(topic);
        db.append(timestamp, std::vector<uint8_t>(data, data + size));
    }
    std::vector<StorageMessage> range_query(
        const std::string& topic, uint64_t start_ts, uint64_t end_ts) override {
        std::vector<StorageMessage> result;
        rosfs::ROSfsDB* db_ptr = nullptr;
        {
            std::shared_lock<std::shared_mutex> lk(map_mu_);
            auto it = dbs_.find(topic);
            if (it == dbs_.end()) return result;
            db_ptr = it->second.get();
        }
        db_ptr->range_query(start_ts, end_ts,
            [&](const rosfs::Record& r) -> bool {
                result.push_back({r.timestamp, r.data});
                return true;
            });
        return result;
    }
    void close() override {
        std::unique_lock<std::shared_mutex> lk(map_mu_);
        for (auto& [k, v] : dbs_) v->close();
        dbs_.clear(); open_ = false;
    }
    bool is_open() const override { return open_; }
    std::string name() const override { return "rosfs"; }
    size_t get_memory_usage_bytes() const override {
        // rosfs uses mmap'd index files; their on-disk size vastly exceeds
        // the resident page count.  Report current process RSS as the engine
        // memory footprint — the mmap'd pages dominate RSS for this backend.
#ifdef __linux__
        FILE* fp = std::fopen("/proc/self/statm", "r");
        if (!fp) return 0;
        long pages = 0;
        if (std::fscanf(fp, "%*d %ld", &pages) != 1) pages = 0;
        std::fclose(fp);
        return static_cast<size_t>(pages) * static_cast<size_t>(sysconf(_SC_PAGESIZE));
#else
        return 0;
#endif
    }
private:
    rosfs::ROSfsDB& get_or_create(const std::string& topic) {
        {
            std::shared_lock<std::shared_mutex> lk(map_mu_);
            auto it = dbs_.find(topic);
            if (it != dbs_.end()) return *it->second;
        }
        std::unique_lock<std::shared_mutex> lk(map_mu_);
        auto it = dbs_.find(topic);
        if (it != dbs_.end()) return *it->second;
        auto db = std::make_unique<rosfs::ROSfsDB>();
        std::string safe = topic;
        for (auto& c : safe) if (c == '/') c = '_';
        db->open(path_ + "/" + safe);
        auto* ptr = db.get();
        dbs_[topic] = std::move(db);
        return *ptr;
    }
    std::string path_;
    bool open_ = false;
    mutable std::shared_mutex map_mu_;
    std::unordered_map<std::string, std::unique_ptr<rosfs::ROSfsDB>> dbs_;
};

}  // namespace ab3dmot_bench

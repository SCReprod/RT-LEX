#pragma once
#include "core/storage_backend.hpp"
#include "core/rt_lex.hpp"

#include <memory>
#include <mutex>

namespace multi_slam {

class RtlexBackend : public StorageBackend {
public:
    void open(const std::string& path) override {
        path_ = path;
        bag_ = std::make_unique<rtlex::Bag>();
        bag_->open(path, rtlex::BagMode::Write);
    }

    void register_topic(const std::string& topic,
                        bool is_fixed, uint32_t fixed_size) override {
        std::lock_guard<std::mutex> lk(mu_);
        std::string safe = sanitize(topic);
        bag_->register_topic(safe, is_fixed, fixed_size);
    }

    void write(const std::string& topic, uint64_t timestamp,
               const uint8_t* data, size_t size) override {
        std::lock_guard<std::mutex> lk(mu_);
        std::string safe = sanitize(topic);
        bag_->write(safe, timestamp, data, size);
    }

    std::vector<StorageMessage> range_query(
        const std::string& topic, uint64_t start_ts, uint64_t end_ts) override {
        std::lock_guard<std::mutex> lk(mu_);
        std::string safe = sanitize(topic);
        auto msgs = bag_->read_messages(safe, start_ts, end_ts);
        std::vector<StorageMessage> out;
        out.reserve(msgs.size());
        for (auto& m : msgs)
            out.push_back({m.timestamp, std::move(m.data)});
        return out;
    }

    void close() override {
        std::lock_guard<std::mutex> lk(mu_);
        if (bag_) { bag_->close(); bag_.reset(); }
    }
    bool is_open() const override { return bag_ != nullptr; }
    std::string name() const override { return "rtlex"; }

    size_t get_memory_usage_bytes() const override {
        // Use RT-LEX's internal API which reports true user-space
        // metadata/index overhead, not OS page cache from mmap'd files.
        if (!bag_) return 0;
        return bag_->get_memory_usage_bytes();
    }

private:
    static std::string sanitize(const std::string& t) {
        if (!t.empty() && t[0] == '/') return t.substr(1);
        return t;
    }
    std::string path_;
    std::mutex mu_;
    std::unique_ptr<rtlex::Bag> bag_;
};

}  // namespace multi_slam

#pragma once
// ---------------------------------------------------------------------------
// DataBridge — thin layer around the RT-LEX engine (rtlex::Bag) that
// provides the write / range-query interface used by algorithm runners.
// ---------------------------------------------------------------------------

#include "types.hpp"
#include "core/rt_lex.hpp"            // RT-LEX public API

#include <memory>
#include <string>
#include <vector>
#include <unordered_set>

namespace algo_bench {

class DataBridge {
public:
    DataBridge() = default;
    ~DataBridge() { close(); }

    /// Open (or create) the RT-LEX database at `path`.
    void open(const std::string& path) {
        bag_ = std::make_unique<rtlex::Bag>();
        bag_->open(path, rtlex::BagMode::Write);
        path_ = path;
    }

    /// Register a topic before writing (required by RT-LEX for fixed-length
    /// optimizations).  Strip leading '/' to avoid absolute-path issues
    /// in RT-LEX's topic directory creation.
    void register_topic(const std::string& topic,
                        bool is_fixed, uint32_t fixed_size = 0) {
        std::string safe = sanitize_topic(topic);
        bag_->register_topic(safe, is_fixed, fixed_size);
        registered_.insert(topic);
    }

    /// Write a sensor message into RT-LEX.
    void write(const SensorMessage& msg) {
        std::string safe = sanitize_topic(msg.topic);
        bag_->write(safe, msg.timestamp_ns,
                    msg.payload.data(), msg.payload.size());
    }

    /// Range query — returns matching messages in [start_ts, end_ts].
    std::vector<rtlex::storage::Message>
    range_query(const std::string& topic,
                uint64_t start_ts, uint64_t end_ts) {
        return bag_->read_messages(sanitize_topic(topic), start_ts, end_ts);
    }

    /// Point query.
    std::optional<rtlex::storage::Message>
    read_at(const std::string& topic, uint64_t timestamp) {
        return bag_->read_at(sanitize_topic(topic), timestamp);
    }

    void close() {
        if (bag_) { bag_->close(); bag_.reset(); }
    }

    bool is_open() const { return bag_ != nullptr; }

private:
    static std::string sanitize_topic(const std::string& topic) {
        // Strip leading '/' to prevent fs::path treating it as absolute
        if (!topic.empty() && topic[0] == '/')
            return topic.substr(1);
        return topic;
    }

    std::unique_ptr<rtlex::Bag> bag_;
    std::string path_;
    std::unordered_set<std::string> registered_;
};

}  // namespace algo_bench

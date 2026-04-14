#pragma once
#include "core/storage_backend.hpp"
#include <rosbag/bag.hpp>

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace multi_slam {

class RosbagBackend : public StorageBackend {
public:
    void open(const std::string& path) override {
        path_ = path;
        std::filesystem::create_directories(path);
        segment_idx_ = 0;
        open_new_segment();
        open_ = true;
    }

    void register_topic(const std::string& /*topic*/,
                        bool /*is_fixed*/, uint32_t /*fixed_size*/) override {}

    void write(const std::string& topic, uint64_t timestamp,
               const uint8_t* data, size_t size) override {
        std::lock_guard<std::mutex> lk(mu_);
        bag_->write(topic, timestamp, data, size);
    }

    std::vector<StorageMessage> range_query(
        const std::string& topic, uint64_t start_ts, uint64_t end_ts) override {
        std::lock_guard<std::mutex> lk(mu_);
        close_current_segment();

        std::vector<StorageMessage> result;
        for (int i = 0; i <= segment_idx_; ++i) {
            std::string seg = segment_path(i);
            if (!std::filesystem::exists(seg)) continue;

            rosbag::Bag reader;
            reader.open(seg, rosbag::BagMode::Read);
            reader.range_query(start_ts, end_ts + 1,
                [&](const rosbag::Message& msg) -> bool {
                    if (msg.topic == topic)
                        result.push_back({msg.timestamp, msg.data});
                    return true;
                });
            reader.close();
        }

        ++segment_idx_;
        open_new_segment();
        return result;
    }

    void close() override {
        std::lock_guard<std::mutex> lk(mu_);
        if (open_) { close_current_segment(); open_ = false; }
    }
    bool is_open() const override { return open_; }
    std::string name() const override { return "rosbag"; }

    size_t get_memory_usage_bytes() const override {
        // Rosbag writes to disk; sum segment file sizes.
        size_t total = 0;
        std::error_code ec;
        for (int i = 0; i <= segment_idx_; ++i) {
            auto sz = std::filesystem::file_size(segment_path(i), ec);
            if (!ec) total += sz;
        }
        return total;
    }

private:
    std::string segment_path(int idx) const {
        return path_ + "/seg_" + std::to_string(idx) + ".bag";
    }

    void open_new_segment() {
        bag_ = std::make_unique<rosbag::Bag>();
        bag_->open(segment_path(segment_idx_), rosbag::BagMode::Write);
    }

    void close_current_segment() {
        if (bag_) { bag_->close(); bag_.reset(); }
    }

    std::string path_;
    bool open_ = false;
    int  segment_idx_ = 0;
    std::mutex mu_;
    std::unique_ptr<rosbag::Bag> bag_;
};

}  // namespace multi_slam

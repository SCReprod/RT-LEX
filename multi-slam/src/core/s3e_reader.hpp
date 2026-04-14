#pragma once
// ---------------------------------------------------------------------------
// S3eReader — reads the pre-converted binary files produced by
// scripts/convert_s3e.py and yields SensorMessages in timestamp order
// across all robots.
//
// Binary file format (same as EurocReader):
//   Header:  NameLen(u32) | Name(N bytes) | IsFixed(u8) | FixedSize(u32) | Count(u64)
//   Records: [ Timestamp(u64) | PayloadLen(u32) | Payload(...) ] × Count
//
// File naming: {robot}_{topic_type}.bin
//   e.g. Alpha_imu.bin, Bob_lidar.bin, Carol_gps.bin
// ---------------------------------------------------------------------------

#include "types.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <queue>
#include <string>
#include <unordered_map>
#include <vector>

namespace multi_slam {

class S3eReader {
public:
    explicit S3eReader(const std::string& converted_dir)
        : dir_(converted_dir) {
        namespace fs = std::filesystem;
        for (auto& entry : fs::directory_iterator(dir_)) {
            if (entry.path().extension() == ".bin")
                bin_files_.push_back(entry.path().string());
        }
        std::sort(bin_files_.begin(), bin_files_.end());
    }

    /// Iterate over all messages in global timestamp order.
    /// callback(msg) returns false to stop early.
    void iterate(std::function<bool(const SensorMessage&)> callback) {
        auto cmp = [](TopicStream* a, TopicStream* b) {
            return a->current.timestamp_ns > b->current.timestamp_ns;
        };
        std::priority_queue<TopicStream*, std::vector<TopicStream*>,
                            decltype(cmp)> pq(cmp);

        std::vector<std::unique_ptr<TopicStream>> streams;

        for (auto& path : bin_files_) {
            auto ts = std::make_unique<TopicStream>();
            ts->ifs.open(path, std::ios::binary);
            if (!ts->ifs) continue;

            // Read header
            uint32_t name_len = 0;
            ts->ifs.read(reinterpret_cast<char*>(&name_len), 4);
            std::string topic_name(name_len, '\0');
            ts->ifs.read(topic_name.data(), name_len);
            ts->topic = topic_name;

            // Extract robot name from topic: "/{Robot}/..."
            ts->robot = extract_robot(topic_name);

            uint8_t is_fixed = 0;
            uint32_t fixed_size = 0;
            uint64_t count = 0;
            ts->ifs.read(reinterpret_cast<char*>(&is_fixed), 1);
            ts->ifs.read(reinterpret_cast<char*>(&fixed_size), 4);
            ts->ifs.read(reinterpret_cast<char*>(&count), 8);
            ts->count = count;
            ts->read  = 0;

            if (read_next(*ts))
                pq.push(ts.get());

            streams.push_back(std::move(ts));
        }

        std::cout << "[S3eReader] Loaded " << streams.size()
                  << " topic streams from " << dir_ << "\n";

        while (!pq.empty()) {
            TopicStream* top = pq.top();
            pq.pop();
            if (!callback(top->current)) return;
            if (read_next(*top))
                pq.push(top);
        }
    }

    /// Iterate messages for a specific robot only.
    void iterate_robot(const std::string& robot,
                       std::function<bool(const SensorMessage&)> callback) {
        iterate([&](const SensorMessage& msg) -> bool {
            if (msg.robot == robot)
                return callback(msg);
            return true;
        });
    }

    /// Return metadata: topic → message count (from headers).
    std::unordered_map<std::string, uint64_t> topic_counts() {
        std::unordered_map<std::string, uint64_t> counts;
        for (auto& path : bin_files_) {
            std::ifstream ifs(path, std::ios::binary);
            if (!ifs) continue;
            uint32_t name_len = 0;
            ifs.read(reinterpret_cast<char*>(&name_len), 4);
            std::string topic(name_len, '\0');
            ifs.read(topic.data(), name_len);
            uint8_t is_fixed = 0;
            uint32_t fixed_size = 0;
            uint64_t count = 0;
            ifs.read(reinterpret_cast<char*>(&is_fixed), 1);
            ifs.read(reinterpret_cast<char*>(&fixed_size), 4);
            ifs.read(reinterpret_cast<char*>(&count), 8);
            counts[topic] = count;
        }
        return counts;
    }

    const std::vector<std::string>& files() const { return bin_files_; }

private:
    struct TopicStream {
        std::string topic;
        std::string robot;
        std::ifstream ifs;
        uint64_t count = 0;
        uint64_t read  = 0;
        SensorMessage current;
    };

    bool read_next(TopicStream& ts) {
        if (ts.read >= ts.count || !ts.ifs) return false;

        uint64_t timestamp = 0;
        uint32_t payload_len = 0;
        ts.ifs.read(reinterpret_cast<char*>(&timestamp), 8);
        ts.ifs.read(reinterpret_cast<char*>(&payload_len), 4);
        if (!ts.ifs) return false;

        ts.current.topic        = ts.topic;
        ts.current.robot        = ts.robot;
        ts.current.timestamp_ns = timestamp;
        ts.current.payload.resize(payload_len);
        ts.ifs.read(reinterpret_cast<char*>(ts.current.payload.data()),
                    payload_len);
        ++ts.read;
        return ts.ifs.good();
    }

    /// Extract robot name from topic like "/{Robot}/sensor".
    static std::string extract_robot(const std::string& topic) {
        // Topic format: "/{Robot}/{sensor_type}"
        if (topic.empty() || topic[0] != '/') return "";
        auto second_slash = topic.find('/', 1);
        if (second_slash == std::string::npos) return topic.substr(1);
        return topic.substr(1, second_slash - 1);
    }

    std::string dir_;
    std::vector<std::string> bin_files_;
};

}  // namespace multi_slam

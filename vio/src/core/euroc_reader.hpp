#pragma once
// ---------------------------------------------------------------------------
// EurocReader — reads the RT-LEX converted binary files produced by
// bench02/scripts/convert_bag.py and yields SensorMessages in timestamp
// order.
//
// Binary file format per topic (written by convert_bag.py):
//   Header:  NameLen(u32) | Name(N bytes) | IsFixed(u8) | FixedSize(u32) | Count(u64)
//   Records: [ Timestamp(u64) | PayloadLen(u32) | Payload(PayloadLen) ] * Count
// ---------------------------------------------------------------------------

#include "types.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <functional>
#include <queue>
#include <string>
#include <vector>

namespace algo_bench {

class EurocReader {
public:
    explicit EurocReader(const std::string& converted_dir)
        : dir_(converted_dir) {
        namespace fs = std::filesystem;
        for (auto& entry : fs::directory_iterator(dir_)) {
            if (entry.path().extension() == ".bin")
                bin_files_.push_back(entry.path().string());
        }
        std::sort(bin_files_.begin(), bin_files_.end());
    }

    /// Iterate over all messages across all topics in global timestamp order.
    /// callback returns false to stop early.
    void iterate(std::function<bool(const SensorMessage&)> callback) {
        // Min-heap: smallest timestamp first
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

            uint8_t is_fixed = 0;
            uint32_t fixed_size = 0;
            uint64_t count = 0;
            ts->ifs.read(reinterpret_cast<char*>(&is_fixed), 1);
            ts->ifs.read(reinterpret_cast<char*>(&fixed_size), 4);
            ts->ifs.read(reinterpret_cast<char*>(&count), 8);
            ts->count = count;
            ts->read  = 0;
            ts->valid = false;

            // Read first record
            if (read_next(*ts)) {
                pq.push(ts.get());
            }
            streams.push_back(std::move(ts));
        }

        // Merge-sort iteration
        while (!pq.empty()) {
            TopicStream* top = pq.top();
            pq.pop();
            if (!callback(top->current)) return;
            if (read_next(*top)) {
                pq.push(top);
            }
        }
    }

    const std::vector<std::string>& files() const { return bin_files_; }

private:
    struct TopicStream {
        std::string topic;
        std::ifstream ifs;
        uint64_t count = 0;
        uint64_t read  = 0;
        SensorMessage current;
        bool valid = false;
    };

    bool read_next(TopicStream& ts) {
        if (ts.read >= ts.count || !ts.ifs) {
            ts.valid = false;
            return false;
        }
        uint64_t timestamp = 0;
        uint32_t payload_len = 0;
        ts.ifs.read(reinterpret_cast<char*>(&timestamp), 8);
        ts.ifs.read(reinterpret_cast<char*>(&payload_len), 4);
        if (!ts.ifs) { ts.valid = false; return false; }

        ts.current.topic        = ts.topic;
        ts.current.timestamp_ns = timestamp;
        ts.current.payload.resize(payload_len);
        ts.ifs.read(reinterpret_cast<char*>(ts.current.payload.data()),
                    payload_len);
        ++ts.read;
        ts.valid = ts.ifs.good();
        return ts.valid;
    }

    std::string dir_;
    std::vector<std::string> bin_files_;
};

}  // namespace algo_bench

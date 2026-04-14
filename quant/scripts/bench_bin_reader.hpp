// bench_bin_reader.hpp - Shared reader for M2DGR bench_bin format
// Binary format per topic file:
//   Header: name_len(4) | topic_name(N) | is_fixed(1) | fixed_size(4) | count(8)
//   Messages: timestamp(8) | data_len(4) | payload(data_len) ...repeated
#pragma once

#include <cstdint>
#include <fstream>
#include <functional>
#include <string>
#include <vector>
#include <filesystem>
#include <algorithm>
#include <iostream>
#include <queue>
#include <memory>

namespace quant {

struct TopicHeader {
    std::string topic_name;
    bool is_fixed;
    uint32_t fixed_size;
    uint64_t count;
};

struct Message {
    uint64_t timestamp;
    std::string topic;
    std::vector<uint8_t> data;
};

// Read a single topic file header
inline TopicHeader read_topic_header(std::ifstream& f) {
    TopicHeader hdr{};
    uint32_t name_len;
    f.read(reinterpret_cast<char*>(&name_len), 4);
    hdr.topic_name.resize(name_len);
    f.read(hdr.topic_name.data(), name_len);
    uint8_t is_fixed;
    f.read(reinterpret_cast<char*>(&is_fixed), 1);
    hdr.is_fixed = is_fixed != 0;
    f.read(reinterpret_cast<char*>(&hdr.fixed_size), 4);
    f.read(reinterpret_cast<char*>(&hdr.count), 8);
    return hdr;
}

// Extract only timestamps from a single bench_bin topic file
inline std::vector<uint64_t> extract_timestamps(const std::string& bin_path) {
    std::ifstream f(bin_path, std::ios::binary);
    if (!f.is_open()) return {};
    auto hdr = read_topic_header(f);
    std::vector<uint64_t> ts;
    ts.reserve(hdr.count);
    for (uint64_t i = 0; i < hdr.count; ++i) {
        uint64_t t;
        if (!f.read(reinterpret_cast<char*>(&t), 8)) break;
        ts.push_back(t);
        uint32_t dlen;
        if (!f.read(reinterpret_cast<char*>(&dlen), 4)) break;
        f.seekg(dlen, std::ios::cur);
    }
    return ts;
}

// Extract timestamps and payload sizes from a topic file
struct TimestampAndSize {
    uint64_t timestamp;
    uint32_t payload_size;
};

inline std::vector<TimestampAndSize> extract_ts_and_sizes(const std::string& bin_path) {
    std::ifstream f(bin_path, std::ios::binary);
    if (!f.is_open()) return {};
    auto hdr = read_topic_header(f);
    std::vector<TimestampAndSize> result;
    result.reserve(hdr.count);
    for (uint64_t i = 0; i < hdr.count; ++i) {
        TimestampAndSize ts{};
        if (!f.read(reinterpret_cast<char*>(&ts.timestamp), 8)) break;
        if (!f.read(reinterpret_cast<char*>(&ts.payload_size), 4)) break;
        result.push_back(ts);
        f.seekg(ts.payload_size, std::ios::cur);
    }
    return result;
}

// Iterate all topic bin files in a bench_bin directory, merged by timestamp
inline void iterate_merged(const std::string& bench_bin_dir,
                           std::function<bool(uint64_t ts, const std::string& topic,
                                              const uint8_t* data, uint32_t len)> callback) {
    namespace fs = std::filesystem;
    struct Entry {
        uint64_t ts;
        std::string topic;
        std::vector<uint8_t> data;
        std::ifstream* file;
        bool operator>(const Entry& o) const { return ts > o.ts; }
    };
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> pq;
    std::vector<std::unique_ptr<std::ifstream>> files;

    for (const auto& e : fs::directory_iterator(bench_bin_dir)) {
        if (!e.is_regular_file() || e.path().extension() != ".bin") continue;
        auto fp = std::make_unique<std::ifstream>(e.path(), std::ios::binary);
        if (!fp->is_open()) continue;
        auto hdr = read_topic_header(*fp);
        Entry ent;
        ent.topic = hdr.topic_name;
        ent.file = fp.get();
        if (fp->read(reinterpret_cast<char*>(&ent.ts), 8)) {
            uint32_t dlen;
            fp->read(reinterpret_cast<char*>(&dlen), 4);
            ent.data.resize(dlen);
            fp->read(reinterpret_cast<char*>(ent.data.data()), dlen);
            pq.push(std::move(ent));
        }
        files.push_back(std::move(fp));
    }

    while (!pq.empty()) {
        Entry cur = std::move(const_cast<Entry&>(pq.top()));
        pq.pop();
        if (!callback(cur.ts, cur.topic, cur.data.data(), cur.data.size()))
            break;
        Entry next;
        next.topic = cur.topic;
        next.file = cur.file;
        if (cur.file->read(reinterpret_cast<char*>(&next.ts), 8)) {
            uint32_t dlen;
            cur.file->read(reinterpret_cast<char*>(&dlen), 4);
            next.data.resize(dlen);
            cur.file->read(reinterpret_cast<char*>(next.data.data()), dlen);
            pq.push(std::move(next));
        }
    }
}

// List all bench_bin directories under a parent path
inline std::vector<std::string> find_bench_bin_dirs(const std::string& parent) {
    namespace fs = std::filesystem;
    std::vector<std::string> dirs;
    for (const auto& e : fs::directory_iterator(parent)) {
        if (e.is_directory()) {
            std::string name = e.path().filename().string();
            if (name.size() > 10 && name.substr(name.size() - 10) == "_bench_bin") {
                dirs.push_back(e.path().string());
            }
        }
    }
    std::sort(dirs.begin(), dirs.end());
    return dirs;
}

// List all .bin files in a bench_bin directory
inline std::vector<std::string> list_bin_files(const std::string& bench_bin_dir) {
    namespace fs = std::filesystem;
    std::vector<std::string> files;
    for (const auto& e : fs::directory_iterator(bench_bin_dir)) {
        if (e.is_regular_file() && e.path().extension() == ".bin")
            files.push_back(e.path().string());
    }
    std::sort(files.begin(), files.end());
    return files;
}

// Concatenate timestamps from multiple bench_bin dirs (sequence concatenation)
// Applies timestamp shift-alignment: each dataset's timestamps are offset so they
// follow the previous dataset's last timestamp + gap_ns
inline std::vector<uint64_t> concatenate_timestamps(
    const std::vector<std::string>& bench_bin_dirs,
    const std::string& topic_filename, // e.g. "handsfree_imu.bin"
    uint64_t gap_ns = 1000000 // 1ms gap between sequences
) {
    std::vector<uint64_t> result;
    uint64_t offset = 0;
    for (const auto& dir : bench_bin_dirs) {
        std::string path = dir + "/" + topic_filename;
        auto ts = extract_timestamps(path);
        if (ts.empty()) continue;
        uint64_t base = ts[0];
        for (auto t : ts) {
            result.push_back(offset + (t - base));
        }
        offset = result.back() + gap_ns;
    }
    return result;
}

} // namespace quant

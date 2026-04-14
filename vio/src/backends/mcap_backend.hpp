#pragma once
#include "core/storage_backend.hpp"

#define MCAP_IMPLEMENTATION
#include <mcap/mcap.hpp>

#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace algo_bench {

// ---------------------------------------------------------------------------
// McapBackend — rolling-segment writer with disk-only range queries.
// No in-memory message cache.  Every range_query() flushes the current
// segment to disk, reads ALL segments via McapReader, then opens a fresh
// segment for subsequent writes.
// ---------------------------------------------------------------------------
class McapBackend : public StorageBackend {
public:
    void open(const std::string& path) override {
        path_ = path;
        std::filesystem::create_directories(path);
        segment_idx_ = 0;
        open_new_segment();
        open_ = true;
    }

    void register_topic(const std::string& topic,
                        bool /*is_fixed*/, uint32_t /*fixed_size*/) override {
        known_topics_.insert(topic);
        get_or_create_channel(topic);
    }

    void write(const std::string& topic, uint64_t timestamp,
               const uint8_t* data, size_t size) override {
        known_topics_.insert(topic);
        auto ch_id = get_or_create_channel(topic);
        mcap::Message msg;
        msg.channelId = ch_id;
        msg.sequence = seq_++;
        msg.logTime = timestamp;
        msg.publishTime = timestamp;
        msg.data = reinterpret_cast<const std::byte*>(data);
        msg.dataSize = size;
        writer_.write(msg);
    }

    std::vector<StorageMessage> range_query(
        const std::string& topic, uint64_t start_ts, uint64_t end_ts) override {
        // 1. Flush the current segment to disk
        close_current_segment();

        std::vector<StorageMessage> result;

        // 2. Read ALL segment files from disk (no memory cache)
        for (int i = 0; i <= segment_idx_; ++i) {
            std::string seg = segment_path(i);
            if (!std::filesystem::exists(seg)) continue;

            mcap::McapReader reader;
            if (!reader.open(seg).ok()) continue;
            reader.readSummary(mcap::ReadSummaryMethod::NoFallbackScan);

            mcap::ReadMessageOptions opts;
            opts.startTime = start_ts;
            opts.endTime   = end_ts + 1;          // endTime is exclusive
            opts.topicFilter = [&topic](std::string_view t) { return t == topic; };
            opts.readOrder = mcap::ReadMessageOptions::ReadOrder::LogTimeOrder;

            auto view = reader.readMessages([](const mcap::Status&) {}, opts);
            for (auto it = view.begin(); it != view.end(); ++it) {
                const auto& msg = it->message;
                result.push_back({
                    msg.logTime,
                    std::vector<uint8_t>(
                        reinterpret_cast<const uint8_t*>(msg.data),
                        reinterpret_cast<const uint8_t*>(msg.data) + msg.dataSize)
                });
            }
            reader.close();
        }

        // 3. Open a fresh segment for subsequent writes
        ++segment_idx_;
        open_new_segment();

        return result;
    }

    void close() override {
        if (open_) { close_current_segment(); open_ = false; }
    }
    bool is_open() const override { return open_; }
    std::string name() const override { return "mcap"; }

    size_t get_memory_usage_bytes() const override {
        // MCAP writer keeps a single chunk buffer in memory.
        // Approximate overhead: 2MB for the writer buffer + channel/schema metadata.
        if (!open_) return 0;
        return 2 * 1024 * 1024 + topic_to_channel_.size() * 256;
    }

private:
    std::string segment_path(int idx) const {
        return path_ + "/seg_" + std::to_string(idx) + ".mcap";
    }

    void open_new_segment() {
        mcap::McapWriterOptions opts("algo_bench");
        opts.compression  = mcap::Compression::None;
        opts.noChunking   = false;
        auto st = writer_.open(segment_path(segment_idx_), opts);
        if (!st.ok()) throw std::runtime_error("MCAP open failed: " + st.message);

        schema_ = mcap::Schema();
        schema_.name = "raw_bytes";
        schema_.encoding = "raw";
        writer_.addSchema(schema_);

        topic_to_channel_.clear();
        for (const auto& t : known_topics_) get_or_create_channel(t);
        writer_open_ = true;
    }

    void close_current_segment() {
        if (writer_open_) { writer_.close(); writer_open_ = false; }
    }

    mcap::ChannelId get_or_create_channel(const std::string& topic) {
        auto it = topic_to_channel_.find(topic);
        if (it != topic_to_channel_.end()) return it->second;
        mcap::Channel ch(topic, "raw", schema_.id);
        writer_.addChannel(ch);
        topic_to_channel_[topic] = ch.id;
        return ch.id;
    }

    std::string path_;
    bool open_ = false;
    bool writer_open_ = false;
    int  segment_idx_ = 0;
    uint32_t seq_ = 0;
    mcap::McapWriter writer_;
    mcap::Schema schema_;
    std::unordered_set<std::string> known_topics_;
    std::unordered_map<std::string, mcap::ChannelId> topic_to_channel_;
};

}  // namespace algo_bench

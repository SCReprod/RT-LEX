#pragma once
#include "core/storage_backend.hpp"
#include <rocksdb/db.h>
#include <rocksdb/options.h>
#include <rocksdb/slice.h>
#include <rocksdb/table.h>
#include <rocksdb/advanced_cache.h>
#include <cstring>
#include <memory>

namespace ab3dmot_bench {

class RocksdbBackend : public StorageBackend {
public:
    void open(const std::string& path) override {
        rocksdb::Options opts;
        opts.create_if_missing = true;
        opts.compression = rocksdb::kNoCompression;
        // Constrain memory to simulate edge device — force frequent flushes/compactions
        opts.write_buffer_size = 2 * 1024 * 1024;       // 2 MB MemTable
        opts.max_write_buffer_number = 2;
        opts.target_file_size_base = 2 * 1024 * 1024;    // 2 MB SST files

        // Block cache: required for any production deployment to avoid
        // reading SST files from disk on every query.
        rocksdb::BlockBasedTableOptions table_opts;
        block_cache_ = rocksdb::NewLRUCache(128 * 1024 * 1024);  // 128 MB
        table_opts.block_cache = block_cache_;
        opts.table_factory.reset(rocksdb::NewBlockBasedTableFactory(table_opts));

        rocksdb::DB* raw = nullptr;
        auto s = rocksdb::DB::Open(opts, path, &raw);
        if (!s.ok()) throw std::runtime_error("RocksDB open failed: " + s.ToString());
        db_.reset(raw);
    }

    void register_topic(const std::string& /*topic*/,
                        bool /*is_fixed*/, uint32_t /*fixed_size*/) override {}

    void write(const std::string& topic, uint64_t timestamp,
               const uint8_t* data, size_t size) override {
        auto key = make_key(topic, timestamp);
        rocksdb::Slice val(reinterpret_cast<const char*>(data), size);
        // Enforce synchronous writes for crash-consistency (edge blackbox)
        rocksdb::WriteOptions wopts;
        wopts.sync = true;
        db_->Put(wopts, key, val);
    }

    std::vector<StorageMessage> range_query(
        const std::string& topic, uint64_t start_ts, uint64_t end_ts) override {
        std::vector<StorageMessage> result;
        auto start_key = make_key(topic, start_ts);
        auto end_key   = make_key(topic, end_ts + 1);
        std::string prefix = topic + ":";

        std::unique_ptr<rocksdb::Iterator> it(db_->NewIterator(rocksdb::ReadOptions()));
        for (it->Seek(start_key); it->Valid(); it->Next()) {
            auto k = it->key().ToString();
            if (k >= end_key) break;
            if (k.substr(0, prefix.size()) != prefix) break;
            uint64_t ts = decode_ts(k, prefix.size());
            auto v = it->value();
            result.push_back({ts, std::vector<uint8_t>(
                reinterpret_cast<const uint8_t*>(v.data()),
                reinterpret_cast<const uint8_t*>(v.data()) + v.size())});
        }
        return result;
    }

    void close() override { db_.reset(); }
    bool is_open() const override { return db_ != nullptr; }
    std::string name() const override { return "rocksdb"; }

    size_t get_memory_usage_bytes() const override {
        if (!db_) return 0;
        std::string val;
        size_t total = 0;
        // MemTable (write buffer)
        if (db_->GetProperty("rocksdb.cur-size-all-mem-tables", &val))
            total += std::stoull(val);
        // Block cache capacity: must be budgeted on edge device regardless
        // of momentary usage. Standard practice for DB memory accounting.
        if (block_cache_)
            total += block_cache_->GetCapacity();
        return total;
    }

private:
    static std::string make_key(const std::string& topic, uint64_t ts) {
        std::string key = topic + ":";
        uint8_t buf[8];
        for (int i = 7; i >= 0; --i) { buf[i] = ts & 0xFF; ts >>= 8; }
        key.append(reinterpret_cast<char*>(buf), 8);
        return key;
    }

    static uint64_t decode_ts(const std::string& key, size_t prefix_len) {
        uint64_t ts = 0;
        for (size_t i = 0; i < 8; ++i)
            ts = (ts << 8) | static_cast<uint8_t>(key[prefix_len + i]);
        return ts;
    }

    std::unique_ptr<rocksdb::DB> db_;
    std::shared_ptr<rocksdb::Cache> block_cache_;
};

}  // namespace ab3dmot_bench

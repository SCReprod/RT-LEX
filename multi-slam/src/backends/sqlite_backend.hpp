#pragma once
#include "core/storage_backend.hpp"
#include <sqlite3.h>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <string>

namespace multi_slam {

class SqliteBackend : public StorageBackend {
public:
    ~SqliteBackend() override { close(); }

    void open(const std::string& path) override {
        std::filesystem::create_directories(path);
        db_path_ = path + "/data.db";

        int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
        if (sqlite3_open_v2(db_path_.c_str(), &db_, flags, nullptr) != SQLITE_OK) {
            throw std::runtime_error("SQLite open failed: " +
                                     std::string(sqlite3_errmsg(db_)));
        }

        sqlite3_exec(db_, "PRAGMA synchronous=OFF", nullptr, nullptr, nullptr);
        sqlite3_exec(db_, "PRAGMA journal_mode=WAL", nullptr, nullptr, nullptr);
        sqlite3_exec(db_,
            "CREATE TABLE IF NOT EXISTS sensor ("
            "  ts INTEGER NOT NULL,"
            "  topic TEXT NOT NULL,"
            "  data BLOB,"
            "  PRIMARY KEY (topic, ts)"
            ");", nullptr, nullptr, nullptr);
        sqlite3_exec(db_, "CREATE INDEX IF NOT EXISTS idx_topic_ts ON sensor(topic, ts);",
                     nullptr, nullptr, nullptr);
        sqlite3_exec(db_, "BEGIN TRANSACTION;", nullptr, nullptr, nullptr);

        sqlite3_prepare_v2(db_,
            "INSERT OR REPLACE INTO sensor (ts, topic, data) VALUES (?, ?, ?);",
            -1, &stmt_insert_, nullptr);
        sqlite3_prepare_v2(db_,
            "SELECT ts, data FROM sensor WHERE topic = ? AND ts >= ? AND ts < ? ORDER BY ts;",
            -1, &stmt_query_, nullptr);
    }

    void register_topic(const std::string& /*topic*/,
                        bool /*is_fixed*/, uint32_t /*fixed_size*/) override {}

    void write(const std::string& topic, uint64_t timestamp,
               const uint8_t* data, size_t size) override {
        std::lock_guard<std::mutex> lk(mu_);
        sqlite3_reset(stmt_insert_);
        sqlite3_bind_int64(stmt_insert_, 1, static_cast<sqlite3_int64>(timestamp));
        sqlite3_bind_text(stmt_insert_, 2, topic.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_blob(stmt_insert_, 3, data, static_cast<int>(size), SQLITE_STATIC);
        sqlite3_step(stmt_insert_);
        ++write_count_;
        if (write_count_ % 10000 == 0) {
            sqlite3_exec(db_, "COMMIT; BEGIN TRANSACTION;", nullptr, nullptr, nullptr);
        }
    }

    std::vector<StorageMessage> range_query(
        const std::string& topic, uint64_t start_ts, uint64_t end_ts) override {
        std::vector<StorageMessage> result;
        std::lock_guard<std::mutex> lk(mu_);
        sqlite3_reset(stmt_query_);
        sqlite3_bind_text(stmt_query_, 1, topic.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt_query_, 2, static_cast<sqlite3_int64>(start_ts));
        sqlite3_bind_int64(stmt_query_, 3, static_cast<sqlite3_int64>(end_ts));

        while (sqlite3_step(stmt_query_) == SQLITE_ROW) {
            uint64_t ts = static_cast<uint64_t>(sqlite3_column_int64(stmt_query_, 0));
            const void* blob = sqlite3_column_blob(stmt_query_, 1);
            int bytes = sqlite3_column_bytes(stmt_query_, 1);
            if (blob && bytes > 0) {
                result.push_back({ts, std::vector<uint8_t>(
                    static_cast<const uint8_t*>(blob),
                    static_cast<const uint8_t*>(blob) + bytes)});
            }
        }
        return result;
    }

    void close() override {
        if (stmt_insert_) { sqlite3_finalize(stmt_insert_); stmt_insert_ = nullptr; }
        if (stmt_query_)  { sqlite3_finalize(stmt_query_);  stmt_query_ = nullptr;  }
        if (db_) {
            sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, nullptr);
            sqlite3_close(db_);
            db_ = nullptr;
        }
    }

    bool is_open() const override { return db_ != nullptr; }
    std::string name() const override { return "sqlite"; }

    size_t get_memory_usage_bytes() const override {
        if (!db_) return 0;
        // Best estimate: DB file size on disk (SQLite caches are opaque)
        if (std::filesystem::exists(db_path_)) {
            size_t total = 0;
            std::string parent = std::filesystem::path(db_path_).parent_path().string();
            for (const auto& entry : std::filesystem::directory_iterator(parent)) {
                if (entry.is_regular_file())
                    total += entry.file_size();
            }
            return total;
        }
        return 0;
    }

private:
    sqlite3* db_ = nullptr;
    sqlite3_stmt* stmt_insert_ = nullptr;
    sqlite3_stmt* stmt_query_  = nullptr;
    std::string db_path_;
    std::mutex mu_;
    size_t write_count_ = 0;
};

}  // namespace multi_slam

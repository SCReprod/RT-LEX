#include "engine/storage_engine.hpp"
#include <sqlite3.h>
#include <filesystem>
#include <mutex>

namespace fs = std::filesystem;

namespace rtlex_bench {

class SQLiteEngine : public StorageEngine {
public:
    void init(const std::string& path, EngineMode mode) override {
        fs::create_directories(path);
        db_path_ = path + "/data.db";
        mode_ = mode;

        int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOMUTEX;
        if (mode == EngineMode::Write || mode == EngineMode::ReadWrite) {
            if (fs::exists(db_path_)) {
                fs::remove(db_path_);
            }
            flags |= SQLITE_OPEN_CREATE;
        }

        if (sqlite3_open_v2(db_path_.c_str(), &db_, flags, nullptr) != SQLITE_OK) {
            throw std::runtime_error("SQLite open failed: " + std::string(sqlite3_errmsg(db_)));
        }
        
        // Enable WAL mode for concurrent reads and writes
        sqlite3_exec(db_, "PRAGMA journal_mode = WAL;", nullptr, nullptr, nullptr);
        sqlite3_exec(db_, "PRAGMA synchronous = NORMAL;", nullptr, nullptr, nullptr);
        sqlite3_exec(db_, "PRAGMA temp_store = MEMORY;", nullptr, nullptr, nullptr);

        if (mode == EngineMode::Write || mode == EngineMode::ReadWrite) {
            sqlite3_exec(db_, "CREATE TABLE IF NOT EXISTS sensor (topic TEXT, ts INTEGER, data BLOB, PRIMARY KEY(topic, ts)) WITHOUT ROWID;", 0, 0, 0);
        }

        sqlite3_prepare_v2(db_, "INSERT INTO sensor (ts, topic, data) VALUES (?, ?, ?);", -1, &stmt_insert_, 0);
    }
    
    void write(const Message& msg) override {
        std::lock_guard<std::mutex> lock(write_mutex_);
        if (write_count_ % 1000 == 0) {
            if (write_count_ > 0) sqlite3_exec(db_, "COMMIT;", 0, 0, 0);
            sqlite3_exec(db_, "BEGIN TRANSACTION;", 0, 0, 0);
        }
        sqlite3_reset(stmt_insert_);
        sqlite3_bind_int64(stmt_insert_, 1, msg.timestamp);
        sqlite3_bind_text(stmt_insert_, 2, msg.topic.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_blob(stmt_insert_, 3, msg.data.data(), msg.data.size(), SQLITE_STATIC);
        sqlite3_step(stmt_insert_);
        write_count_++;
        total_payload_bytes_.fetch_add(msg.data.size(), std::memory_order_relaxed);
    }
    
    size_t range_query(const std::string& topic, 
                       uint64_t start_ts, uint64_t end_ts) override {
        // Each reader thread gets its own NOMUTEX read-only connection and prepared stmt
        thread_local sqlite3* local_db = nullptr;
        thread_local sqlite3_stmt* local_stmt = nullptr;

        if (local_db == nullptr) {
            if (sqlite3_open_v2(db_path_.c_str(), &local_db,
                    SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
                return 0;
            }
            const char* sql = "SELECT data FROM sensor WHERE topic = ? AND ts >= ? AND ts < ?;";
            if (sqlite3_prepare_v2(local_db, sql, -1, &local_stmt, nullptr) != SQLITE_OK) {
                sqlite3_close(local_db);
                local_db = nullptr;
                return 0;
            }
        }

        sqlite3_reset(local_stmt);
        sqlite3_clear_bindings(local_stmt);
        sqlite3_bind_text(local_stmt, 1, topic.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_int64(local_stmt, 2, start_ts);
        sqlite3_bind_int64(local_stmt, 3, end_ts);

        size_t count = 0;
        while (sqlite3_step(local_stmt) == SQLITE_ROW) {
            const void* data = sqlite3_column_blob(local_stmt, 0);
            int bytes = sqlite3_column_bytes(local_stmt, 0);
            if (data && bytes > 0) {
                count++;
            }
        }
        return count;
    }
    
    StorageBreakdown get_storage_breakdown() override {
        StorageBreakdown stats;
        std::string parent = fs::path(db_path_).parent_path();
        if (!fs::exists(parent)) return stats;

        size_t db_file_size = 0;

        for (const auto& entry : fs::directory_iterator(parent)) {
            size_t fsize = fs::file_size(entry);
            std::string ext = entry.path().extension().string();
            stats.total_bytes += fsize;

            if (ext == ".db") {
                db_file_size = fsize;
            } else if (ext == ".wal" || ext == ".shm") {
                stats.meta_bytes += fsize;
            }
        }

        size_t payload = total_payload_bytes_.load();
        if (payload > 0 && db_file_size >= payload) {
            stats.data_bytes = payload;
            stats.index_bytes = db_file_size - payload; 
        } else {
            stats.data_bytes = db_file_size; 
        }

        return stats;
    }
    
    void flush() override {
        std::lock_guard<std::mutex> lock(write_mutex_);
        if (write_count_ > 0 && write_count_ % 1000 != 0) {
            sqlite3_exec(db_, "COMMIT;", 0, 0, 0);
            sqlite3_exec(db_, "BEGIN TRANSACTION;", 0, 0, 0);
        }
    }
    
    void close() override {
        if (stmt_insert_) {
            sqlite3_finalize(stmt_insert_);
            stmt_insert_ = nullptr;
        }
        if (db_) {
            sqlite3_exec(db_, "COMMIT;", 0, 0, 0);  // commit any pending batch
            sqlite3_close(db_);
            db_ = nullptr;
        }
    }
    
    std::string name() const override { return "sqlite"; }
    
private:
    sqlite3* db_ = nullptr;
    sqlite3_stmt* stmt_insert_ = nullptr;
    std::string db_path_;
    EngineMode mode_;
    std::mutex write_mutex_;
    size_t write_count_ = 0;
};

}  // namespace rtlex_bench

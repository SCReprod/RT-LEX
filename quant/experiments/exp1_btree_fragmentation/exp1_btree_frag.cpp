/*
 * Experiment 1: B+ Tree Monotonic Insertion Fragmentation Test
 *
 * Baselines: 
 * - SQLite Opt (Memory-like bypass)
 * - SQLite ROSbag (WAL + NORMAL sync, measures Transient Space)
 * - Berkeley DB (B+ Tree)
 * - LMDB (CoW B+ Tree)
 * - WiredTiger (B+ Tree)
 */

#include "bench_bin_reader.hpp"

#include <sqlite3.h>
#include <db.h>
#include <lmdb.h>
#include <wiredtiger.h>

#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <numeric>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <filesystem>
#include <algorithm>
#include <random>

namespace fs = std::filesystem;

// 模拟真实 ROS Pub/Sub 网络和队列带来的时间戳微小乱序
void apply_ros_jitter(std::vector<uint64_t>& ts, size_t window_size = 10) {
    std::mt19937 gen(42); // 固定随机种子以保证实验完全可复现
    for (size_t i = 0; i + window_size <= ts.size(); i += window_size) {
        std::shuffle(ts.begin() + i, ts.begin() + i + window_size, gen);
    }
}

// ======================== SQLite Backend ========================

struct SQLiteResult {
    double elapsed_sec;
    uint64_t db_file_size;
    uint64_t raw_data_size;
    double space_amplification;
    int64_t page_count;
    int64_t page_size;
    int64_t freelist_count;
};

// 模式 1: 极限优化 (原版，不刷盘，关闭日志)
SQLiteResult run_sqlite_opt_test(const std::vector<uint64_t>& timestamps,
                                 const std::string& db_path,
                                 uint32_t payload_size) {
    SQLiteResult result{};
    const uint64_t n = timestamps.size();
    result.raw_data_size = n * (sizeof(uint64_t) + payload_size);
    std::vector<uint8_t> payload(payload_size, 0xAB);

    fs::remove(db_path);
    fs::remove(db_path + "-journal");
    fs::remove(db_path + "-wal");

    sqlite3* db = nullptr;
    sqlite3_open(db_path.c_str(), &db);

    sqlite3_exec(db, "PRAGMA journal_mode=DELETE;", nullptr, nullptr, nullptr);
    sqlite3_exec(db, "PRAGMA synchronous=OFF;", nullptr, nullptr, nullptr);
    sqlite3_exec(db, "PRAGMA cache_size=1000;", nullptr, nullptr, nullptr);

    sqlite3_exec(db, "CREATE TABLE sensor(ts INTEGER PRIMARY KEY, payload BLOB);", nullptr, nullptr, nullptr);

    sqlite3_stmt* stmt = nullptr;
    sqlite3_prepare_v2(db, "INSERT INTO sensor(ts, payload) VALUES(?,?);", -1, &stmt, nullptr);

    auto t0 = std::chrono::steady_clock::now();
    sqlite3_exec(db, "BEGIN TRANSACTION;", nullptr, nullptr, nullptr);
    for (uint64_t i = 0; i < n; ++i) {
        sqlite3_bind_int64(stmt, 1, static_cast<int64_t>(timestamps[i]));
        sqlite3_bind_blob(stmt, 2, payload.data(), payload_size, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_reset(stmt);

        if ((i + 1) % 100000 == 0) {
            sqlite3_exec(db, "COMMIT;", nullptr, nullptr, nullptr);
            sqlite3_exec(db, "BEGIN TRANSACTION;", nullptr, nullptr, nullptr);
        }
    }
    sqlite3_exec(db, "COMMIT;", nullptr, nullptr, nullptr);
    auto t1 = std::chrono::steady_clock::now();
    result.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();

    sqlite3_finalize(stmt);

    auto exec_int = [&](const char* sql) -> int64_t {
        sqlite3_stmt* s = nullptr;
        sqlite3_prepare_v2(db, sql, -1, &s, nullptr);
        int64_t val = 0;
        if (sqlite3_step(s) == SQLITE_ROW) val = sqlite3_column_int64(s, 0);
        sqlite3_finalize(s);
        return val;
    };
    result.page_count = exec_int("PRAGMA page_count;");
    result.page_size = exec_int("PRAGMA page_size;");
    result.freelist_count = exec_int("PRAGMA freelist_count;");
    sqlite3_close(db);

    struct stat st;
    if (stat(db_path.c_str(), &st) == 0) result.db_file_size = st.st_size;
    result.space_amplification = static_cast<double>(result.db_file_size) / result.raw_data_size;

    return result;
}

// 模式 2: ROSbag 真实模拟 (WAL + NORMAL + 捕捉瞬时空间放大)
SQLiteResult run_sqlite_rosbag_test(const std::vector<uint64_t>& timestamps,
                                    const std::string& db_path,
                                    uint32_t payload_size) {
    SQLiteResult result{};
    const uint64_t n = timestamps.size();
    result.raw_data_size = n * (sizeof(uint64_t) + payload_size);
    std::vector<uint8_t> payload(payload_size, 0xAB);

    fs::remove(db_path);
    fs::remove(db_path + "-journal");
    fs::remove(db_path + "-wal");
    fs::remove(db_path + "-shm");

    sqlite3* db = nullptr;
    sqlite3_open(db_path.c_str(), &db);

    sqlite3_exec(db, "PRAGMA journal_mode=WAL;", nullptr, nullptr, nullptr);
    sqlite3_exec(db, "PRAGMA synchronous=NORMAL;", nullptr, nullptr, nullptr);
    sqlite3_exec(db, "PRAGMA cache_size=1000;", nullptr, nullptr, nullptr);

    sqlite3_exec(db, "CREATE TABLE sensor(ts INTEGER PRIMARY KEY, payload BLOB);", nullptr, nullptr, nullptr);

    sqlite3_stmt* stmt = nullptr;
    sqlite3_prepare_v2(db, "INSERT INTO sensor(ts, payload) VALUES(?,?);", -1, &stmt, nullptr);

    auto t0 = std::chrono::steady_clock::now();
    sqlite3_exec(db, "BEGIN TRANSACTION;", nullptr, nullptr, nullptr);
    for (uint64_t i = 0; i < n; ++i) {
        sqlite3_bind_int64(stmt, 1, static_cast<int64_t>(timestamps[i]));
        sqlite3_bind_blob(stmt, 2, payload.data(), payload_size, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_reset(stmt);

        if ((i + 1) % 1000 == 0) { // 减小 Batch，模拟真实高频刷盘
            sqlite3_exec(db, "COMMIT;", nullptr, nullptr, nullptr);
            sqlite3_exec(db, "BEGIN TRANSACTION;", nullptr, nullptr, nullptr);
        }
    }
    sqlite3_exec(db, "COMMIT;", nullptr, nullptr, nullptr);
    
    // 模拟运行期正常的后台刷盘，而不是强制回收 WAL
    sqlite3_exec(db, "PRAGMA wal_checkpoint(PASSIVE);", nullptr, nullptr, nullptr);
    
    auto t1 = std::chrono::steady_clock::now();
    result.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();

    sqlite3_finalize(stmt);

    // 【核心修改】：在 sqlite3_close() 之前统计大小！
    // 此时数据库仍处于“运行中”状态，-wal 和 -shm 文件都在磁盘上占据着真实空间
    uint64_t total_size = 0;
    struct stat st;
    if (stat(db_path.c_str(), &st) == 0) total_size += st.st_size;
    if (stat((db_path + "-wal").c_str(), &st) == 0) total_size += st.st_size;
    if (stat((db_path + "-shm").c_str(), &st) == 0) total_size += st.st_size;
    
    result.db_file_size = total_size;
    result.space_amplification = static_cast<double>(result.db_file_size) / result.raw_data_size;

    auto exec_int = [&](const char* sql) -> int64_t {
        sqlite3_stmt* s = nullptr;
        sqlite3_prepare_v2(db, sql, -1, &s, nullptr);
        int64_t val = 0;
        if (sqlite3_step(s) == SQLITE_ROW) val = sqlite3_column_int64(s, 0);
        sqlite3_finalize(s);
        return val;
    };
    result.page_count = exec_int("PRAGMA page_count;");
    result.page_size = exec_int("PRAGMA page_size;");
    result.freelist_count = exec_int("PRAGMA freelist_count;");
    
    sqlite3_close(db);

    return result;
}

// ======================== Berkeley DB Backend ========================

struct BDBResult {
    double elapsed_sec;
    uint64_t db_file_size;
    uint64_t raw_data_size;
    double space_amplification;
};

BDBResult run_bdb_test(const std::vector<uint64_t>& timestamps,
                       const std::string& db_path,
                       uint32_t payload_size) {
    BDBResult result{};
    const uint64_t n = timestamps.size();
    result.raw_data_size = n * (sizeof(uint64_t) + payload_size);
    std::vector<uint8_t> payload(payload_size, 0xAB);

    fs::remove(db_path);

    DB* dbp = nullptr;
    int ret = db_create(&dbp, nullptr, 0);
    if (ret != 0) return result;

    dbp->set_pagesize(dbp, 4096);
    ret = dbp->open(dbp, nullptr, db_path.c_str(), nullptr, DB_BTREE, DB_CREATE, 0664);
    if (ret != 0) return result;

    auto t0 = std::chrono::steady_clock::now();
    DBT key, data;
    for (uint64_t i = 0; i < n; ++i) {
        memset(&key, 0, sizeof(key));
        memset(&data, 0, sizeof(data));

        uint64_t ts = timestamps[i];
        key.data = &ts;
        key.size = sizeof(ts);
        data.data = payload.data();
        data.size = payload_size;

        dbp->put(dbp, nullptr, &key, &data, 0);
    }
    dbp->sync(dbp, 0);
    auto t1 = std::chrono::steady_clock::now();
    result.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();

    dbp->close(dbp, 0);

    struct stat st;
    if (stat(db_path.c_str(), &st) == 0) result.db_file_size = st.st_size;
    result.space_amplification = static_cast<double>(result.db_file_size) / result.raw_data_size;

    return result;
}

// ======================== LMDB Backend ========================

struct LMDBResult {
    double elapsed_sec;
    uint64_t db_file_size;
    uint64_t raw_data_size;
    double space_amplification;
};

LMDBResult run_lmdb_test(const std::vector<uint64_t>& timestamps,
                         const std::string& db_dir,
                         uint32_t payload_size) {
    LMDBResult result{};
    const uint64_t n = timestamps.size();
    result.raw_data_size = n * (sizeof(uint64_t) + payload_size);
    std::vector<uint8_t> payload(payload_size, 0xAB);

    fs::remove_all(db_dir);
    fs::create_directories(db_dir);

    MDB_env* env = nullptr;
    MDB_dbi dbi;
    MDB_txn* txn = nullptr;

    int rc = mdb_env_create(&env);
    if (rc != 0) return result;

    mdb_env_set_mapsize(env, 10ULL * 1024 * 1024 * 1024);
    rc = mdb_env_open(env, db_dir.c_str(), 0, 0664);
    if (rc != 0) {
        mdb_env_close(env);
        return result;
    }

    rc = mdb_txn_begin(env, nullptr, 0, &txn);
    mdb_dbi_open(txn, nullptr, 0, &dbi);
    mdb_txn_commit(txn);

    auto t0 = std::chrono::steady_clock::now();
    const size_t BATCH = 10000;
    for (uint64_t i = 0; i < n; ) {
        rc = mdb_txn_begin(env, nullptr, 0, &txn);
        if (rc != 0) break;

        size_t batch_end = std::min(i + BATCH, n);
        for (; i < batch_end; ++i) {
            uint64_t ts = timestamps[i];
            MDB_val key, data;
            key.mv_size = sizeof(ts);
            key.mv_data = &ts;
            data.mv_size = payload_size;
            data.mv_data = payload.data();
            rc = mdb_put(txn, dbi, &key, &data, 0);
            if (rc != 0) break;
        }
        mdb_txn_commit(txn);
    }
    mdb_env_sync(env, 1);
    auto t1 = std::chrono::steady_clock::now();
    result.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();

    mdb_dbi_close(env, dbi);
    mdb_env_close(env);

    std::string data_mdb = db_dir + "/data.mdb";
    struct stat st;
    if (stat(data_mdb.c_str(), &st) == 0) result.db_file_size = st.st_size;
    result.space_amplification = static_cast<double>(result.db_file_size) / result.raw_data_size;

    fs::remove_all(db_dir);
    return result;
}

// ======================== WiredTiger Backend ========================

struct WTResult {
    double elapsed_sec;
    uint64_t db_file_size;
    uint64_t raw_data_size;
    double space_amplification;
};

WTResult run_wt_test(const std::vector<uint64_t>& timestamps,
                     const std::string& db_dir,
                     uint32_t payload_size) {
    WTResult result{};
    const uint64_t n = timestamps.size();
    result.raw_data_size = n * (sizeof(uint64_t) + payload_size);
    std::vector<uint8_t> payload(payload_size, 0xAB);

    fs::remove_all(db_dir);
    fs::create_directories(db_dir);

    WT_CONNECTION* conn = nullptr;
    WT_SESSION* session = nullptr;
    WT_CURSOR* cursor = nullptr;

    int ret = wiredtiger_open(db_dir.c_str(), nullptr,
        "create,cache_size=256M,statistics=(all)", &conn);
    if (ret != 0) return result;

    conn->open_session(conn, nullptr, nullptr, &session);

    session->create(session, "table:sensor",
        "key_format=Q,value_format=u,"
        "internal_page_max=4KB,leaf_page_max=4KB,"
        "allocation_size=4KB");

    session->open_cursor(session, "table:sensor", nullptr, nullptr, &cursor);

    auto t0 = std::chrono::steady_clock::now();

    const size_t BATCH = 10000;
    for (uint64_t i = 0; i < n; ) {
        session->begin_transaction(session, nullptr);
        size_t batch_end = std::min(i + BATCH, n);
        for (; i < batch_end; ++i) {
            cursor->set_key(cursor, timestamps[i]);
            WT_ITEM item;
            item.data = payload.data();
            item.size = payload_size;
            cursor->set_value(cursor, &item);
            cursor->insert(cursor);
        }
        session->commit_transaction(session, nullptr);
    }
    session->checkpoint(session, nullptr);

    auto t1 = std::chrono::steady_clock::now();
    result.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();

    cursor->close(cursor);
    session->close(session, nullptr);
    conn->close(conn, nullptr);

    uint64_t total_size = 0;
    for (auto& entry : fs::recursive_directory_iterator(db_dir)) {
        if (entry.is_regular_file()) {
            total_size += entry.file_size();
        }
    }
    result.db_file_size = total_size;
    result.space_amplification = static_cast<double>(result.db_file_size) / result.raw_data_size;

    fs::remove_all(db_dir);
    return result;
}

// ======================== Main ========================

int main(int argc, char* argv[]) {
    if (argc < 3) {
        std::cerr << "Usage: " << argv[0] << " <output_csv> <bench_bin_dir1> [bench_bin_dir2 ...]\n";
        return 1;
    }

    std::string output_csv = argv[1];
    std::vector<std::string> bench_dirs;
    for (int i = 2; i < argc; ++i) {
        bench_dirs.push_back(argv[i]);
    }

    std::vector<std::string> imu_topics = {
        "dvs_imu.bin", "handsfree_imu.bin", "camera_imu.bin"
    };

    const std::string tmp_dir = "/tmp/quant_exp1";
    fs::create_directories(tmp_dir);

    std::ofstream csv(output_csv);
    csv << "system,topic,num_keys,payload_size,raw_data_bytes,db_file_bytes,"
        << "space_amplification,elapsed_sec,write_throughput_kops,"
        << "page_count,page_size,freelist_count\n";

    std::vector<uint32_t> payload_sizes = {64, 128, 256, 512};

    for (const auto& topic_file : imu_topics) {
        std::cout << "\n=== Topic: " << topic_file << " ===\n";

        auto timestamps = quant::concatenate_timestamps(bench_dirs, topic_file, 1640227);
        if (timestamps.empty()) {
            std::cout << "  Skipping (no data)\n";
            continue;
        }
        std::cout << "  Total concatenated timestamps: " << timestamps.size() << "\n";

        // 【关键逻辑】：引入真实的传感器乱序 Jitter，打破 B 树的完美单调假设
        apply_ros_jitter(timestamps, 10);
        std::cout << "  [!] Applied ROS Jitter (window=10) to break strict monotonicity.\n";

        for (uint32_t psz : payload_sizes) {
            std::cout << "  Payload size: " << psz << " bytes\n";

            // SQLite (Optimized)
            {
                std::string db_path = tmp_dir + "/sqlite_opt_" + topic_file + "_" + std::to_string(psz) + ".db";
                auto r = run_sqlite_opt_test(timestamps, db_path, psz);
                double tput = (timestamps.size() / 1000.0) / r.elapsed_sec;
                std::cout << "    SQLite (Opt):    space_amp=" << r.space_amplification << " time=" << r.elapsed_sec << "s\n";
                csv << "sqlite_opt," << topic_file << "," << timestamps.size() << ","
                    << psz << "," << r.raw_data_size << "," << r.db_file_size << ","
                    << r.space_amplification << "," << r.elapsed_sec << ","
                    << tput << "," << r.page_count << "," << r.page_size << "," << r.freelist_count << "\n";
            }

            // SQLite (ROSbag Real)
            {
                std::string db_path = tmp_dir + "/sqlite_real_" + topic_file + "_" + std::to_string(psz) + ".db";
                auto r = run_sqlite_rosbag_test(timestamps, db_path, psz);
                double tput = (timestamps.size() / 1000.0) / r.elapsed_sec;
                std::cout << "    SQLite (ROSbag): space_amp=" << r.space_amplification << " time=" << r.elapsed_sec << "s\n";
                csv << "sqlite_rosbag," << topic_file << "," << timestamps.size() << ","
                    << psz << "," << r.raw_data_size << "," << r.db_file_size << ","
                    << r.space_amplification << "," << r.elapsed_sec << ","
                    << tput << "," << r.page_count << "," << r.page_size << "," << r.freelist_count << "\n";
            }

            // Berkeley DB
            {
                std::string db_path = tmp_dir + "/bdb_" + topic_file + "_" + std::to_string(psz) + ".db";
                auto r = run_bdb_test(timestamps, db_path, psz);
                double tput = (timestamps.size() / 1000.0) / r.elapsed_sec;
                std::cout << "    BDB:             space_amp=" << r.space_amplification << " time=" << r.elapsed_sec << "s\n";
                csv << "berkeleydb," << topic_file << "," << timestamps.size() << ","
                    << psz << "," << r.raw_data_size << "," << r.db_file_size << ","
                    << r.space_amplification << "," << r.elapsed_sec << "," << tput << ",,,,\n";
            }

            // LMDB
            {
                std::string db_dir = tmp_dir + "/lmdb_" + topic_file + "_" + std::to_string(psz);
                auto r = run_lmdb_test(timestamps, db_dir, psz);
                double tput = (timestamps.size() / 1000.0) / r.elapsed_sec;
                std::cout << "    LMDB:            space_amp=" << r.space_amplification << " time=" << r.elapsed_sec << "s\n";
                csv << "lmdb," << topic_file << "," << timestamps.size() << ","
                    << psz << "," << r.raw_data_size << "," << r.db_file_size << ","
                    << r.space_amplification << "," << r.elapsed_sec << "," << tput << ",,,,\n";
            }

            // WiredTiger
            {
                std::string wt_dir = tmp_dir + "/wt_" + topic_file + "_" + std::to_string(psz);
                auto r = run_wt_test(timestamps, wt_dir, psz);
                double tput = (timestamps.size() / 1000.0) / r.elapsed_sec;
                std::cout << "    WT:              space_amp=" << r.space_amplification << " time=" << r.elapsed_sec << "s\n";
                csv << "wiredtiger," << topic_file << "," << timestamps.size() << ","
                    << psz << "," << r.raw_data_size << "," << r.db_file_size << ","
                    << r.space_amplification << "," << r.elapsed_sec << "," << tput << ",,,,\n";
            }
        }
    }

    csv.close();
    fs::remove_all(tmp_dir);

    std::cout << "\nResults written to: " << output_csv << "\n";
    return 0;
}
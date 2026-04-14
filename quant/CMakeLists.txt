cmake_minimum_required(VERSION 3.14)
project(quant_motivation_experiments CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_BUILD_TYPE Release)

# ============================================================
# Paths to pre-built baselines
# ============================================================
set(BASELINE_DIR "${CMAKE_SOURCE_DIR}/../baselines")
set(ROCKSDB_DIR  "${BASELINE_DIR}/rocksdb")
set(SQLITE_DIR   "${BASELINE_DIR}/sqlite-autoconf-3510200")
set(PGM_DIR      "${BASELINE_DIR}/PGM-index")
set(ALEX_DIR     "${BASELINE_DIR}/ALEX")
set(LIPP_DIR     "${BASELINE_DIR}/lipp")
set(LMDB_DIR     "${BASELINE_DIR}/lmdb/liblmdb")
set(WT_DIR       "${BASELINE_DIR}/wiredtiger")
set(RTLEX_DIR    "${CMAKE_SOURCE_DIR}/../src")

# Shared bench_bin reader header
include_directories(${CMAKE_SOURCE_DIR}/scripts)

# ============================================================
# Experiment 1: B+ Tree Fragmentation (SQLite + BerkeleyDB + LMDB + WiredTiger)
# ============================================================
add_executable(exp1_btree_frag experiments/exp1_btree_fragmentation/exp1_btree_frag.cpp)
target_include_directories(exp1_btree_frag SYSTEM PRIVATE
    ${SQLITE_DIR}
    ${LMDB_DIR}
    ${WT_DIR}/build/include
)
target_compile_options(exp1_btree_frag PRIVATE -isystem /usr/include)
target_link_directories(exp1_btree_frag PRIVATE /usr/lib/x86_64-linux-gnu)
target_link_libraries(exp1_btree_frag
    ${SQLITE_DIR}/libsqlite3.a
    ${LMDB_DIR}/liblmdb.a
    ${WT_DIR}/build/libwiredtiger.a
    -ldb
    pthread dl
)

# ============================================================
# Experiment 2: LSM MemTable Tradeoff (RocksDB)
# ============================================================
add_executable(exp2_lsm_memtable experiments/exp2_lsm_memtable/exp2_lsm_memtable.cpp)
target_include_directories(exp2_lsm_memtable PRIVATE ${ROCKSDB_DIR}/include)
target_link_libraries(exp2_lsm_memtable
    ${ROCKSDB_DIR}/librocksdb.a
    pthread dl z snappy lz4 zstd bz2
)

# ============================================================
# Experiment 3: TSDB Edge Memory & CPU Overhead (C++, via Docker + libcurl)
# ============================================================
add_executable(exp3_storage_memory experiments/exp3_tsdb_resource/exp3_storage_memory.cpp)
target_link_libraries(exp3_storage_memory curl pthread)

# ============================================================
# Experiment 4: Learned Index Memory Scaling (PGM, ALEX, LIPP)
# ============================================================
add_executable(exp4_learned_index experiments/exp4_learned_index_memory/exp4_learned_index.cpp)
target_include_directories(exp4_learned_index PRIVATE
    ${PGM_DIR}/include
    ${ALEX_DIR}/src
    ${LIPP_DIR}/src
)
target_compile_features(exp4_learned_index PRIVATE cxx_std_17)
set_target_properties(exp4_learned_index PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_compile_options(exp4_learned_index PRIVATE -march=native -fopenmp)
target_link_libraries(exp4_learned_index pthread gomp)

# ============================================================
# Experiment 5: Periodicity & Jitter Analysis (pure C++)
# ============================================================
add_executable(exp5_jitter experiments/exp5_periodicity_jitter/exp5_jitter.cpp)
target_link_libraries(exp5_jitter pthread)

# ============================================================
# Experiment 5b: Segment Count Analysis (links RT-LEX core)
# ============================================================
add_executable(exp5_segment_count experiments/exp5_periodicity_jitter/exp5_segment_count.cpp)
target_include_directories(exp5_segment_count PRIVATE
    ${RTLEX_DIR}/include
    ${CMAKE_SOURCE_DIR}/scripts
)
target_link_libraries(exp5_segment_count
    ${RTLEX_DIR}/build/librt_lex_core.a
    pthread
)

cmake_minimum_required(VERSION 3.14)
project(multi_slam_bench C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT MSVC)
    add_compile_options(-O3 -march=native -Wall -pthread -g)
endif()

# ---------------------------------------------------------------------------
# Path configuration (relative to this project)
# ---------------------------------------------------------------------------
set(RTLEX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../src")
set(BASELINES_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../baselines")
set(SQLITE_ROOT "${BASELINES_ROOT}/sqlite-autoconf-3510200")

# ---------------------------------------------------------------------------
# RT-LEX
# ---------------------------------------------------------------------------
include_directories(${RTLEX_ROOT}/include)
set(RTLEX_LIB "${RTLEX_ROOT}/build/librt_lex_core.a")
if(NOT EXISTS ${RTLEX_LIB})
    message(FATAL_ERROR "RT-LEX library not found at ${RTLEX_LIB}. Build RT-LEX first.")
endif()

# ---------------------------------------------------------------------------
# Baseline storage engines
# ---------------------------------------------------------------------------
# RocksDB
set(ROCKSDB_ROOT "${BASELINES_ROOT}/rocksdb")
include_directories(${ROCKSDB_ROOT}/include)
set(ROCKSDB_LIB "${ROCKSDB_ROOT}/librocksdb.a")

# Rosbag
set(ROSBAG_ROOT "${BASELINES_ROOT}/rosbag")
include_directories(${ROSBAG_ROOT}/include)
set(ROSBAG_LIB "${ROSBAG_ROOT}/build/librosbag_core.a")

# ROSfs
set(ROSFS_ROOT "${BASELINES_ROOT}/rosfs")
include_directories(${ROSFS_ROOT}/include)
set(ROSFS_LIB "${ROSFS_ROOT}/build/librosfs.a")

# MCAP (header-only, needs lz4 + zstd)
include_directories(${BASELINES_ROOT}/mcap/cpp/mcap/include)

# SQLite3
include_directories(${SQLITE_ROOT})
set(SQLITE_LIB "${SQLITE_ROOT}/libsqlite3.a")

# ---------------------------------------------------------------------------
# Core dependencies
# ---------------------------------------------------------------------------
find_package(Eigen3 REQUIRED)
find_package(Boost REQUIRED COMPONENTS system filesystem thread)

message(STATUS "Eigen3:  ${EIGEN3_INCLUDE_DIR}")
message(STATUS "Boost:   ${Boost_VERSION}")

# ---------------------------------------------------------------------------
# Include paths
# ---------------------------------------------------------------------------
include_directories(
    src
    ${EIGEN3_INCLUDE_DIR}
    ${Boost_INCLUDE_DIRS}
)

# ---------------------------------------------------------------------------
# Benchmark sources
# ---------------------------------------------------------------------------
set(BENCHMARK_SRCS
    src/core/metric_logger.cpp
    src/core/storage_factory.cpp
    src/main.cpp
)

# ---------------------------------------------------------------------------
# Executable
# ---------------------------------------------------------------------------
add_executable(multi_slam_bench ${BENCHMARK_SRCS})

target_link_libraries(multi_slam_bench
    ${RTLEX_LIB}
    ${ROCKSDB_LIB}
    ${ROSBAG_LIB}
    ${ROSFS_LIB}
    ${SQLITE_LIB}
    ${Boost_LIBRARIES}
    snappy
    lz4
    zstd
    bz2
    z
    pthread
    dl
)

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS multi_slam_bench DESTINATION bin)

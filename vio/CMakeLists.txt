cmake_minimum_required(VERSION 3.14)
project(algo_benchmark C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT MSVC)
    add_compile_options(-O3 -march=native -Wall -pthread -g)
endif()

# ---------------------------------------------------------------------------
# Path configuration
# ---------------------------------------------------------------------------
set(RTLEX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../src")
set(OPENVINS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../applications/open_vins")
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
# OpenVINS dependencies
# ---------------------------------------------------------------------------
find_package(Eigen3 REQUIRED)
find_package(OpenCV 3 QUIET)
if(NOT OpenCV_FOUND)
    find_package(OpenCV 4 REQUIRED)
endif()
find_package(Boost REQUIRED COMPONENTS system filesystem thread date_time)
find_package(Ceres REQUIRED)

message(STATUS "Eigen3:  ${EIGEN3_INCLUDE_DIR}")
message(STATUS "OpenCV:  ${OpenCV_VERSION}")
message(STATUS "Boost:   ${Boost_VERSION}")
message(STATUS "Ceres:   ${Ceres_VERSION}")

# Disable ROS for the OpenVINS build
add_definitions(-DROS_AVAILABLE=0)

# ---------------------------------------------------------------------------
# Include paths
# ---------------------------------------------------------------------------
include_directories(
    src       
    ${OPENVINS_ROOT}/ov_msckf/src
    ${OPENVINS_ROOT}/ov_core/src
    ${OPENVINS_ROOT}/ov_init/src
    ${EIGEN3_INCLUDE_DIR}
    ${Boost_INCLUDE_DIRS}
    ${CERES_INCLUDE_DIRS}
)

# ---------------------------------------------------------------------------
# OpenVINS source files (compiled inline, ROS-free build)
# ---------------------------------------------------------------------------
file(GLOB_RECURSE OVCORE_SRCS "${OPENVINS_ROOT}/ov_core/src/*.cpp")
list(FILTER OVCORE_SRCS EXCLUDE REGEX ".*test_profile\\.cpp$")
list(FILTER OVCORE_SRCS EXCLUDE REGEX ".*test_webcam\\.cpp$")
list(FILTER OVCORE_SRCS EXCLUDE REGEX ".*test_tracking\\.cpp$")

file(GLOB_RECURSE OVINIT_SRCS "${OPENVINS_ROOT}/ov_init/src/*.cpp")
list(FILTER OVINIT_SRCS EXCLUDE REGEX ".*test_dynamic_init\\.cpp$")
list(FILTER OVINIT_SRCS EXCLUDE REGEX ".*test_dynamic_mle\\.cpp$")
list(FILTER OVINIT_SRCS EXCLUDE REGEX ".*test_simulation\\.cpp$")
list(FILTER OVINIT_SRCS EXCLUDE REGEX ".*Simulator\\.cpp$")

set(OVMSCKF_SRCS
    ${OPENVINS_ROOT}/ov_msckf/src/state/State.cpp
    ${OPENVINS_ROOT}/ov_msckf/src/state/StateHelper.cpp
    ${OPENVINS_ROOT}/ov_msckf/src/state/Propagator.cpp
    ${OPENVINS_ROOT}/ov_msckf/src/core/VioManager.cpp
    ${OPENVINS_ROOT}/ov_msckf/src/core/VioManagerHelper.cpp
    ${OPENVINS_ROOT}/ov_msckf/src/update/UpdaterHelper.cpp
    ${OPENVINS_ROOT}/ov_msckf/src/update/UpdaterMSCKF.cpp
    ${OPENVINS_ROOT}/ov_msckf/src/update/UpdaterSLAM.cpp
    ${OPENVINS_ROOT}/ov_msckf/src/update/UpdaterZeroVelocity.cpp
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
add_executable(algo_benchmark
    ${BENCHMARK_SRCS}
    ${OVCORE_SRCS}
    ${OVINIT_SRCS}
    ${OVMSCKF_SRCS}
)

target_link_libraries(algo_benchmark
    ${RTLEX_LIB}
    ${ROCKSDB_LIB}
    ${ROSBAG_LIB}
    ${ROSFS_LIB}
    ${SQLITE_LIB}
    ${Boost_LIBRARIES}
    ${OpenCV_LIBRARIES}
    ${CERES_LIBRARIES}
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
install(TARGETS algo_benchmark DESTINATION bin)
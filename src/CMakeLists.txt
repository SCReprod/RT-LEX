cmake_minimum_required(VERSION 3.14) # GTest requires at least 3.14
project(rt_lex)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 开启优化和 AVX2
if(MSVC)
    add_compile_options(/O2 /arch:AVX2)
else()
    add_compile_options(-O3 -mavx2 -march=native -Wall -pthread -g) # 开启 -g 以便调试
endif()

include_directories(include)

# === 1. Fetch GoogleTest automatically ===
include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
)
# For Windows: Prevent overriding the parent project's compiler/linker settings
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# === 2. Core Library ===
add_library(rt_lex_core
    src/common/mmap_file.cpp
    src/common/direct_file.cpp
    src/common/segmented_file.cpp  
    src/model/segmented_model.cpp
    src/storage/paged_index.cpp
    src/core/rt_lex.cpp
    src/storage/raw_data_log.cpp    
    src/core/topic_manager.cpp
    src/core/backend_metadata.cpp   
)

if(UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(rt_lex_core Threads::Threads)
endif()

# === 3. Tools & Tests ===
# 传递测试数据目录给 C++ 代码
add_definitions(-DTEST_DATA_DIR="${CMAKE_BINARY_DIR}/test_data")

add_subdirectory(tests)

# 旧的示例 (可选保留)
# add_executable(benchmark_write examples/benchmark_write.cpp)
# target_link_libraries(benchmark_write rt_lex_core)

add_executable(simple_example examples/simple_example.cpp)
target_link_libraries(simple_example rt_lex_core)
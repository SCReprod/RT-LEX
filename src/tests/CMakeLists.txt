# 创建存放 Mock 数据的目录
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/test_data)

# --- Tool: Mock Data Generator ---
add_executable(data_generator tools/data_generator.cpp)
target_link_libraries(data_generator rt_lex_core)

# --- Unit Tests ---
add_executable(unit_tests
    unit/test_bit_packer.cpp
    unit/test_model.cpp
    unit/test_index_correctness.cpp
    
    # 存储层测试
    unit/test_raw_data_log.cpp
    
    # 元数据测试
    unit/test_backend_metadata.cpp
    
    # 集成测试
    unit/test_full_stack.cpp
    
    # [新增] 前端接口测试
    unit/test_frontend.cpp

    unit/test_concurrency.cpp # [NEW]

    unit/test_memory_api.cpp  # [NEW] Memory API test
)

target_link_libraries(unit_tests
    GTest::gtest_main
    rt_lex_core
)

add_custom_command(
    TARGET unit_tests PRE_BUILD
    COMMAND $<TARGET_FILE:data_generator>
    COMMENT "Generating mock data for tests..."
)

include(GoogleTest)
gtest_discover_tests(unit_tests)
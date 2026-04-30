cmake_minimum_required(VERSION 3.20)

# MemoryRovol 模块单元测试 (TeamC)
# 覆盖: LRU缓存, 核心API, L1原始卷, 遗忘引擎, L2特征层, L3结构层, L4模式层, 检索系统
# 对齐: 看板v15.0 C-W1-003 / 规范手册v13.2 TEST-01~10

set(MEMORYROVOL_TEST_TARGETS
    test_lru_cache
    test_memoryrovol_core
    test_layer1_raw
    test_forgetting
    test_layer2_feature
    test_layer3_structure
    test_layer4_pattern
    test_retrieval
)

foreach(test ${MEMORYROVOL_TEST_TARGETS})
    add_executable(${test} ${test}.c ${CMAKE_CURRENT_SOURCE_DIR}/test_memoryrovol_stubs.c)
    target_include_directories(${test} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        ${CMAKE_CURRENT_SOURCE_DIR}/../../commons/utils/memory/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../../commons/utils/string/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../../commons/platform/include
    )
    target_link_libraries(${test} PRIVATE 
        agentos_memoryrovol 
        agentos_common
        agentos_coreloopthree
    )
    
    if(UNIX AND NOT APPLE)
        target_link_options(${test} PRIVATE -Wl,--allow-multiple-definition)
    endif()
    
    add_test(NAME ${test} COMMAND ${test})
    message(STATUS "  memoryrovol test: ${test}")
endforeach()

message(STATUS "  memoryrovol_tests: configured (${MEMORYROVOL_TEST_TARGETS})")

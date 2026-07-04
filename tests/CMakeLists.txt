cmake_minimum_required(VERSION 3.20)

# MemoryRovol 模块单元测试 (TeamC)
# 覆盖: LRU缓存, 核心API, L1原始卷, 遗忘引擎, L2特征层, L3结构层, L4模式层, 检索系统
# 对齐: 看板v15.0 C-W1-003 / 规范手册v13.2 TEST-01~10

set(MEMORYROVOL_TEST_TARGETS
    test_lru_cache
    test_memoryrovol_core
    test_layer1_raw
    test_layer2_feature
    test_retrieval
    test_config
    test_license
    test_license_gating
    test_vector_store
    test_full_stack_integration
    test_l1_throughput_bench
    test_l2_embedding_recall
    test_l3_graph_perf
    test_l4_clustering_quality
    test_encoding_contracts
    test_memory_swap
)
if(NOT MEMORYROVOL_OSS)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_forgetting)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_layer3_structure)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_layer4_pattern)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_miner)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_persistence)
    list(APPEND MEMORYROVOL_TEST_TARGETS e2e_l3_l4)
endif()

if(NOT MEMORYROVOL_EMBEDDED)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_frag_monitor)
endif()

# 确定头文件搜索路径
set(TEST_EXTRA_INCLUDE_DIRS "")
if(TARGET agentos_common)
    # AgentRT 树内构建：目标已存在
    set(TEST_LINK_LIBS agentos_memoryrovol agentos_common agentos_coreloopthree)
else()
    # 独立构建：使用手动路径
    if(AGENTOS_ROOT AND EXISTS "${AGENTOS_ROOT}/AgentRT-stubs/agentos")
        set(TEST_EXTRA_INCLUDE_DIRS
            ${AGENTOS_ROOT}/AgentRT-stubs/agentos/commons/utils/memory/include
            ${AGENTOS_ROOT}/AgentRT-stubs/agentos/commons/utils/string/include
            ${AGENTOS_ROOT}/AgentRT-stubs/agentos/commons/platform/include
            ${AGENTOS_ROOT}/AgentRT-stubs/agentos/commons/utils/error/include
            ${AGENTOS_ROOT}/AgentRT-stubs/agentos/commons/utils/compat/include
            ${AGENTOS_ROOT}/AgentRT-stubs/agentos/atoms/corekern/include
            ${AGENTOS_ROOT}/AgentRT-stubs/agentos/atoms/coreloopthree/include
            ${AGENTOS_ROOT}/AgentRT-stubs/agentos/atoms/coreloopthree/src/cognition
        )
    endif()
    set(TEST_LINK_LIBS agentos_memoryrovol)
    if(TARGET agentos_common)
        list(APPEND TEST_LINK_LIBS agentos_common)
    endif()
    if(TARGET agentos_coreloopthree)
        list(APPEND TEST_LINK_LIBS agentos_coreloopthree)
    endif()
endif()

foreach(test ${MEMORYROVOL_TEST_TARGETS})
    add_executable(${test} ${test}.c ${CMAKE_CURRENT_SOURCE_DIR}/test_memoryrovol_stubs.c)
    target_include_directories(${test} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        ${TEST_EXTRA_INCLUDE_DIRS}
    )
    target_link_libraries(${test} PRIVATE ${TEST_LINK_LIBS})
    target_compile_definitions(${test} PRIVATE MEMORYROVOL_TESTING AGENTOS_COMPLIANCE_IMPL)
    
    if(UNIX)
        target_link_libraries(${test} PRIVATE m)
    endif()
    
    # 吞吐基准测试需要 zlib (压缩比验证)
    if(${test} STREQUAL "test_l1_throughput_bench")
        find_package(ZLIB REQUIRED)
        target_link_libraries(${test} PRIVATE ZLIB::ZLIB)
    endif()
    
    if(UNIX AND NOT APPLE)
        target_link_options(${test} PRIVATE -Wl,--allow-multiple-definition)
    endif()
    
    add_test(NAME ${test} COMMAND ${test})
    set_tests_properties(${test} PROPERTIES ENVIRONMENT "MEMORYROVOL_TESTING=1")
    message(STATUS "  memoryrovol test: ${test}")
endforeach()

message(STATUS "  memoryrovol_tests: configured (${MEMORYROVOL_TEST_TARGETS})")

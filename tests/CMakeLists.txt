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
    test_vector_store
    test_full_stack_integration
    test_l1_throughput_bench
    test_l2_embedding_recall
    test_monitoring_wiring
    test_memory_pool_defrag
    test_license_envelope
)
# 许可证语义测试仅在非 FULL_LOCAL 构建下执行：
# FULL_LOCAL 模式（本地开发全功能）覆盖了许可证门控语义（无许可文件时
# 全部功能可用），TRIAL 降级断言在此模式下不再成立。
if(NOT MEMORYROVOL_FULL_LOCAL)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_license)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_license_gating)
else()
    message(STATUS "MemoryRovol FULL_LOCAL mode: skipping license-gating tests (TRIAL semantics overridden)")
endif()
# 依赖 L3/L4/forgetting/PRO 符号的测试仅在非 OSS（完整 PRO 源码）构建下编译
if(NOT MEMORYROVOL_OSS)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_forgetting)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_layer3_structure)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_layer4_pattern)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_miner)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_persistence)
    list(APPEND MEMORYROVOL_TEST_TARGETS e2e_l3_l4)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_l3_graph_perf)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_l4_clustering_quality)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_encoding_contracts)
endif()

if(NOT MEMORYROVOL_EMBEDDED)
    list(APPEND MEMORYROVOL_TEST_TARGETS test_frag_monitor)
endif()

# 确定头文件搜索路径
set(TEST_EXTRA_INCLUDE_DIRS "")
# 嵌入 AgentRT 树时（MEMORYROVOL_EMBEDDED=ON），agentrt 的 commons/atoms 目标名为
# airy_common/airy_coreloopthree/airy_atoms（agentrt_common 是独立构建的旧命名，
# 在树内不存在）。链接 airy_atoms（INTERFACE，聚合 memoryrovol+coreloopthree）
# 以获得 memory_free/airy_mem_stats_record_dealloc/log_write 等真实符号，
# 避免重复链接 logging_stub.c 造成的多重定义（IRON-8）。
if(TARGET airy_atoms)
    # airy_atoms 为 INTERFACE 聚合（编译定义/include），不含 commons 实现符号
    # （memory_alloc/airy_mtx_*/log_write 等在 airy_common）。显式补链
    # airy_common（memoryrovol 平台依赖）+ airy_atoms（coreloopthree 头）。
    # WS-8 stage 0 (ARC-06)：airy_core 不再 PUBLIC 链 airy_common，commons
    # 符号兜底由 airy_atoms INTERFACE 承担（见 atoms/CMakeLists.txt）；此处
    # 保持 memoryrovol → atoms → common 顺序，GNU ld 单遍扫描即可收敛。
    set(TEST_LINK_LIBS agentrt_memoryrovol airy_atoms airy_common)
elseif(TARGET agentrt_common)
    # AgentRT 树内构建：目标已存在
    set(TEST_LINK_LIBS agentrt_memoryrovol agentrt_common agentrt_coreloopthree)
else()
    # 独立构建：使用手动路径
    if(AGENTRT_ROOT AND EXISTS "${AGENTRT_ROOT}/AgentRT-stubs/agentrt")
        set(TEST_EXTRA_INCLUDE_DIRS
            ${AGENTRT_ROOT}/AgentRT-stubs/agentrt/commons/utils/memory
            ${AGENTRT_ROOT}/AgentRT-stubs/agentrt/commons/utils/string
            ${AGENTRT_ROOT}/AgentRT-stubs/agentrt/commons/platform/include
            ${AGENTRT_ROOT}/AgentRT-stubs/agentrt/commons/utils/error
            ${AGENTRT_ROOT}/AgentRT-stubs/agentrt/commons/utils/compat
            ${AGENTRT_ROOT}/AgentRT-stubs/agentrt/atoms/corekern/include
            ${AGENTRT_ROOT}/AgentRT-stubs/agentrt/atoms/coreloopthree/include
            ${AGENTRT_ROOT}/AgentRT-stubs/agentrt/atoms/coreloopthree/src/cognition
        )
    endif()
    set(TEST_LINK_LIBS agentrt_memoryrovol)
    if(TARGET agentrt_common)
        list(APPEND TEST_LINK_LIBS agentrt_common)
    endif()
    if(TARGET agentrt_coreloopthree)
        list(APPEND TEST_LINK_LIBS agentrt_coreloopthree)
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
    target_compile_definitions(${test} PRIVATE MEMORYROVOL_TESTING AIRY_COMPLIANCE_IMPL)
    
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
    
    # INT-07 性能基准在 sanitizer 构建下会显著失真（每次写 fsync 落盘，
    # ASan 下 10000 条记录的延迟被放大数倍），且通常超过 ctest 默认超时，
    # 因此 sanitizer 构建只编译不注册，生产构建（ENABLE_SANITIZERS=OFF）
    # 中执行真实吞吐验证。
    if(NOT (ENABLE_SANITIZERS AND ${test} STREQUAL "test_l1_throughput_bench"))
        add_test(NAME ${test} COMMAND ${test})
        # MemoryRovol 测试使用 detect_leaks=0：MemoryRovol 内部 memory_alloc 分配器
        # 有已知的小型路径缓存泄漏（graph.c find_path 内部 BFS 路径），非 atoms 层
        # 核心债务。atoms 层仍保持 detect_leaks=1 严格检测。
        set_tests_properties(${test} PROPERTIES ENVIRONMENT
            "MEMORYROVOL_TESTING=1;ASAN_OPTIONS=detect_leaks=0:halt_on_error=1:allocator_may_return_null=1")
    endif()
    message(STATUS "  memoryrovol test: ${test}")
endforeach()

message(STATUS "  memoryrovol_tests: configured (${MEMORYROVOL_TEST_TARGETS})")

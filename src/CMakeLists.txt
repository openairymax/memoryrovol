# src/CMakeLists.txt
# MemoryRovol 模块源文件列表
# 支持 OSS (L1+L2) 和 PRO (L1+L2+L3+L4+forgetting) 双模式构建

# === L1 原始卷源文件（OSS + PRO 共享） ===
set(L1_SOURCES
    layer1_raw/compression.c
    layer1_raw/metadata.c
    layer1_raw/serialization.c
    # §45.68：storage.c 由 714 行拆为三单元（G24 单文件 < 500 行）：
    # 路径与生命周期、单条记录读写删、批量枚举与刷盘。
    layer1_raw/storage.c
    layer1_raw/storage_path.c
    layer1_raw/storage_scan.c
    layer1_raw/layer1_raw_io.c
    layer1_raw/layer1_raw_queue.c
    layer1_raw/async_storage_utils.c
)

# === L1 增强存储源文件（暂不纳入构建） ===
# advanced_storage 系列（advanced_storage.c/async/cache/utils）为生产级增强存储
# 设计稿，但当前引用 agentrt 中不存在的 API（airy_mr_random_uint32、
# airy_mr_get_monotonic_time_ns、AIRY_EAUTH、DEFAULT_COMPRESSION_LEVEL），
# 且无任何调用方（孤儿 API）。按 IRON-2（禁止桩/未实现功能引入构建），
# 暂不纳入 CMake；待与现网 API 契约对齐后方可启用。
# 对应头文件：advanced_storage.h/advanced_storage_async.h/advanced_storage_cache.h/advanced_storage_utils.h

# === L2 特征层源文件（OSS + PRO 共享） ===
# 注：hybrid.c（weighted/rrf/adaptive 混合检索）已于 2026-08-24 删除——
# 三个导出函数零调用、无头文件声明、无测试引用（确定性死代码）。
# 若未来需要 BM25+向量混合检索，按 layer2_feature.h 契约重新实现。
# §45.65：原 996 行的 index.c 拆为三单元（每件 < 500 行）：index.c 保留
# airy_mr_l2_* 公共 API 与文本嵌入生成、index_hnsw.c 承载单层导航原语
# （余弦相似度/随机层级/启发式邻居选择/双向边）、index_build.c 承载图
# 生命周期与 KNN 检索；HNSW 节点与索引结构定义收拢到 index_internal.h，
# 对外契约仍是 layer2_feature.h。
# §45.66：原 1206 行的 embedder.c 按后端归属拆为三单元（每件 < 500 行）：
# embedder.c 保留进程级单例、惰性初始化与公共 API（airy_mr_embedder_*）、
# embedder_http.c 承载 OpenAI/DeepSeek 远端后端（curl + cJSON）、
# embedder_backend.c 承载 BM25+TF-IDF/hash/SentenceTransformers/ONNX 本地
# 后端；实例布局与后端枚举收拢到 embedder_internal.h，对外契约
# （embedder.h / layer2_feature.h）零改动。
set(L2_SOURCES
    layer2_feature/bm25.c
    layer2_feature/embedder.c
    layer2_feature/embedder_http.c
    layer2_feature/embedder_backend.c
    layer2_feature/index.c
    layer2_feature/index_hnsw.c
    layer2_feature/index_build.c
    layer2_feature/index_store.c
    layer2_feature/similarity.c
)

# === L3 结构层源文件（仅 PRO） ===
# §45.64：原 1444 行的 graph.c 拆为四单元（每件 < 500 行）：graph.c 哈希表/
# 生命周期/实体写入、graph_relation.c 关系与边校验/查询、graph_path.c 路径
# 查找与 BFS、graph_query.c 统计/邻域/置信度传播；节点与图谱结构定义收拢
# 到 graph_internal.h，对外契约仍是 layer3_structure.h。
set(L3_SOURCES
    layer3_structure/binder.c
    layer3_structure/graph.c
    layer3_structure/graph_relation.c
    layer3_structure/graph_path.c
    layer3_structure/graph_query.c
    layer3_structure/graph_store.c
    layer3_structure/relation.c
    layer3_structure/sequence.c
    layer3_structure/unbinder.c
)

# === L4 模式层源文件（仅 PRO） ===
set(L4_SOURCES
    # §45.75：clustering.c 由 592 行拆为四单元（G24 单文件 < 500 行）：
    # 生命周期与聚类编排、epsilon 肘部估计、邻域图与 DBSCAN 扩展、质心与质量门禁。
    # 引擎结构与单元间契约收拢到 clustering_internal.h。
    layer4_pattern/clustering.c
    layer4_pattern/clustering_eps.c
    layer4_pattern/clustering_graph.c
    layer4_pattern/clustering_quality.c
    # §45.70：miner.c 由 806 行拆为五单元（G24 单文件 < 500 行）：
    # 生命周期与数据源、单次挖掘流水线、三步计算原语、规则生成、自动线程。
    # 上下文结构体与默认宏收拢到 miner_internal.h。
    layer4_pattern/miner.c
    layer4_pattern/miner_mine.c
    layer4_pattern/miner_cluster.c
    layer4_pattern/miner_rules.c
    layer4_pattern/miner_auto.c
    layer4_pattern/miner_discover.c
    layer4_pattern/layer4_pattern.c
    layer4_pattern/rule_seed.c
    layer4_pattern/pattern_validate.c
    read/l4_rank.c
    # §45.74：persistence.c 由 611 行拆为三单元（G24 单文件 < 500 行）：
    # 生命周期与噪声阈值配置、0D 并查集与边图计算、特征收集与质量评分排序。
    layer4_pattern/persistence.c
    layer4_pattern/persistence_core.c
    layer4_pattern/persistence_feature.c
    layer4_pattern/persistence_io.c
    layer4_pattern/validator.c
    # §45.67：llm_client 由 1226 行单文件拆为四单元（G24 单文件 < 500 行）：
    # 生命周期/降级路径、单轮 HTTP 交换、完整双思考编排、双思考提示词。
    # 后两者在双思考不可用的构建里是空翻译单元，内部以 typedef 占位。
    llm_client.c
    llm_client_http.c
    llm_client_dual.c
    llm_client_prompt.c
)

# === 遗忘引擎源文件（仅 PRO） ===
set(FORGETTING_SOURCES
    forgetting/archive.c
    # §45.73：forgetting/decay.c 由 620 行拆为四单元（G24 单文件 < 500 行）：
    # 引擎生命周期与 exp 查表、三种权重原语、单条权重查询、自适应学习。
    forgetting/decay.c
    forgetting/decay_weight.c
    forgetting/decay_get.c
    forgetting/decay_adaptive.c
    forgetting/prune.c
    forgetting/revive.c
)

# === 检索层源文件（OSS + PRO 共享） ===
set(RETRIEVAL_SOURCES
    # §45.72：retrieval/cache.c 由 646 行拆为五单元（G24 单文件 < 500 行）：
    # 生命周期与配置、哈希表与 LRU 原语、读路径、写路径与淘汰、统计与清扫。
    retrieval/cache.c
    retrieval/cache_ht.c
    retrieval/cache_get.c
    retrieval/cache_put.c
    retrieval/cache_stats.c
    retrieval/energy.c
    retrieval/retrieval.c
)

# === 检索层高级源文件（仅 PRO） ===
set(RETRIEVAL_PRO_SOURCES
    retrieval/attractor.c
    retrieval/mount.c
    retrieval/rerank.c
    retrieval/rerank_prompt.c
)

# === 核心源文件（OSS + PRO 共享） ===
# §45.59：原 2274 行的 memoryrovol.c 按职责拆为六族单元（每件 SLOC < 500），
# 跨单元常量与工具契约集中在 memoryrovol_internal.h；memoryrovol.c 保留
# importance 打分与写前去重两项共享工具。
# §45.63：原 1509 行的 license.c 按职责拆为五单元（每件 < 500 行，
# G24 阈值）：license.c 入口与公共 API、license_parse.c 公钥/Base64/CRC32/
# 验签/JSON 解析、license_trial.c 试用期与写入配额、license_crl.c CRL/OCSP、
# license_metering.c 计量与配额；跨单元契约集中在 license_internal.h，
# 对外契约（include/license.h）与行为不变。
set(CORE_SOURCES
    config.c
    cross_layer_event_queue.c
    license.c
    license_parse.c
    license_json.c
    license_store.c
    license_trial.c
    license_crl.c
    license_ocsp.c
    license_ocsp_io.c
    license_metering.c
    # §45.69：garbage_collector.c 由 687 行拆为三单元（G24 单文件 < 500 行）：
    # 生命周期与对象登记、标记-清扫引擎、统计与池登记。
    garbage_collector.c
    gc_engine.c
    gc_stats.c
    lru_cache.c
    lru_cache_stats.c
    memory_optimizer.c
    memory_pool.c
    memory_pool_defrag.c
    memoryrovol.c
    lifecycle/init.c
    lifecycle/handle.c
    lifecycle/pattern_store.c
    write/add.c
    evolve/evolve.c
    read/retrieve.c
    read/raw_ops.c
    read/query.c
    introspect/introspect.c
    l3/l3_bind.c
    memoryrovol_bridge_api.c
    vector_store.c
    # §45.71：monitoring.c 由 652 行拆为四单元（G24 单文件 < 500 行）：
    # 生命周期与采集线程、四类采集入口、健康评分与健康检查、统计报告与阈值预警。
    monitoring.c
    monitoring_record.c
    monitoring_health.c
    monitoring_stats.c
    monitoring_metrics.c
    frag_monitor.c
)

# === 根据构建模式组合源文件 ===
if(MEMORYROVOL_OSS)
    set(MR_SOURCES
        ${CORE_SOURCES}
        ${L1_SOURCES}
        ${L2_SOURCES}
        ${RETRIEVAL_SOURCES}
    )
elseif(MEMORYROVOL_PRO_MODE)
    add_library(agentrt_memoryrovol STATIC IMPORTED)
    set_target_properties(agentrt_memoryrovol PROPERTIES
        IMPORTED_LOCATION "${MEMORYROVOL_PRO_LIB}"
    )
    return()
else()
    set(MR_SOURCES
        ${CORE_SOURCES}
        ${L1_SOURCES}
        ${L2_SOURCES}
        ${L3_SOURCES}
        ${L4_SOURCES}
        ${FORGETTING_SOURCES}
        ${RETRIEVAL_SOURCES}
        ${RETRIEVAL_PRO_SOURCES}
    )
endif()

add_library(agentrt_memoryrovol STATIC ${MR_SOURCES})

# 独立构建模式：编译 AgentRT 平台工具源文件
# 嵌入 AgentRT 树时（MEMORYROVOL_EMBEDDED=ON，见 atoms/memoryrovol/CMakeLists.txt）
# 不编译平台源与 logging_stub——这些符号由 agentrt 完整树提供
# （logging.c/airy_mem_stats_record_alloc 等），重复编译会导致
# log_write/log_write_va 等多重定义链接错误（IRON-8 修复）。
if(NOT TARGET agentrt_atoms AND NOT MEMORYROVOL_EMBEDDED)
    # AGENTRT_INCLUDE_DIR 已在顶层 CMakeLists.txt 中正确设置
    #（指向 AgentRT/agentrt 或 AgentRT-stubs/agentrt）
    # 从 AGENTRT_INCLUDE_DIR 推导平台源文件路径
    # platform_sync.c 提供 airy_mtx_*/airy_cond_*/airy_thread_* 实现，
    # 独立构建（OSS/预编译）必须包含，否则库内同步原语符号未定义
    #（IRON-8：OSS 库需可被 TUI 独立二进制直接链接）。
    set(_PLATFORM_SRC_BASE "${AGENTRT_INCLUDE_DIR}")
    # memory_core.c 是 memory_alloc/calloc/realloc/free 与 memory_init 的
    # 唯一实现（lru_cache 等 L1 组件直接调用这套入口）；memory_debug_core.c
    # 提供 free_debug_node 与泄漏检查，memory_core.c 的调试链表直接依赖它；
    # clock.c 提供 airy_time_ns/ms，platform_time.c 提供 airy_time_wall_ms，
    # L1 存储的等待预算与调试时间戳都取自这两处。四者都属于平台底座，
    # 独立构建必须一并编译——缺任一，静态库能出但任何可执行目标都会在
    # 链接期留下未定义符号。
    set(AGENTRT_PLATFORM_SOURCES
        ${_PLATFORM_SRC_BASE}/commons/platform/src/platform.c
        ${_PLATFORM_SRC_BASE}/commons/platform/src/platform_sync.c
        ${_PLATFORM_SRC_BASE}/commons/platform/src/platform_time.c
        ${_PLATFORM_SRC_BASE}/commons/utils/memory/memory_core.c
        ${_PLATFORM_SRC_BASE}/commons/utils/memory/memory_debug_core.c
        ${_PLATFORM_SRC_BASE}/commons/utils/memory/memory_stats_reporter.c
        ${_PLATFORM_SRC_BASE}/commons/utils/compat/compat.c
        ${AGENTRT_ATOMS_DIR}/corekern/src/time/clock.c
        logging_stub.c
    )
    target_sources(agentrt_memoryrovol PRIVATE ${AGENTRT_PLATFORM_SOURCES})
    if(AIRY_COMPLIANCE_STRICT)
        # memory_core.c 以 libc malloc/free 为底座实现 AIRY_MALLOC/AIRY_FREE，
        # 毒化面下必须由实现方显式豁免，否则循环依赖。
        set_source_files_properties(
            ${_PLATFORM_SRC_BASE}/commons/utils/memory/memory_core.c
            ${_PLATFORM_SRC_BASE}/commons/utils/memory/memory_debug_core.c
            ${_PLATFORM_SRC_BASE}/commons/utils/memory/memory_stats_reporter.c
            ${_PLATFORM_SRC_BASE}/commons/utils/compat/compat.c
            PROPERTIES COMPILE_DEFINITIONS "AIRY_COMPLIANCE_IMPL"
        )
    endif()
    # 对平台源文件放宽编译警告（第三方代码）
    set_source_files_properties(
        ${_PLATFORM_SRC_BASE}/commons/utils/memory/memory_core.c
        ${_PLATFORM_SRC_BASE}/commons/utils/memory/memory_debug_core.c
        ${_PLATFORM_SRC_BASE}/commons/utils/memory/memory_stats_reporter.c
        ${_PLATFORM_SRC_BASE}/commons/utils/compat/compat.c
        ${_PLATFORM_SRC_BASE}/commons/platform/src/platform.c
        ${_PLATFORM_SRC_BASE}/commons/platform/src/platform_time.c
        PROPERTIES COMPILE_FLAGS "-Wno-unused-parameter -Wno-unused-variable"
    )
endif()

# OSS 模式添加编译定义
if(MEMORYROVOL_OSS)
    target_compile_definitions(agentrt_memoryrovol PUBLIC MEMORYROVOL_OSS)
endif()

# FULL_LOCAL 开发模式：license.c 在无许可证文件时解锁全部功能
# （互斥校验见顶层 CMakeLists.txt：仅源码 PRO 构建允许开启）
if(TARGET agentrt_atoms)
    target_link_libraries(agentrt_memoryrovol PUBLIC agentrt_atoms)
endif()

target_include_directories(agentrt_memoryrovol PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/include>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/types>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/memory>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/logging>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/string>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/sync>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/types>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/error>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/io>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/security>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/compat>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/observability>
     $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/include>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/execution>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/cognition>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/cache>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/ipc>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/network>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/utils/strategy>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/commons/platform/include>
    $<BUILD_INTERFACE:${AGENTRT_INCLUDE_DIR}/daemons/common/include>
    $<BUILD_INTERFACE:${AGENTRT_ATOMS_DIR}>
    $<BUILD_INTERFACE:${AGENTRT_ATOMS_DIR}/taskflow/include>
    $<BUILD_INTERFACE:${AGENTRT_ATOMS_DIR}/corekern/include>
    $<INSTALL_INTERFACE:include/agentos/memoryrovol>
)

target_link_libraries(agentrt_memoryrovol PRIVATE
    $<TARGET_NAME_IF_EXISTS:agentrt_core>
    ${FAISS_LIBRARIES}
    ${LIBCURL_LIBRARIES}
    ${CJSON_LIBRARIES}
    ${SQLITE3_LIBRARIES}
    $<$<NOT:$<BOOL:${WIN32}>>:Threads::Threads>
    $<$<AND:$<BOOL:${OpenSSL_FOUND}>,$<NOT:$<BOOL:${MEMORYROVOL_OSS}>>>:OpenSSL::SSL>
    $<$<AND:$<BOOL:${OpenSSL_FOUND}>,$<NOT:$<BOOL:${MEMORYROVOL_OSS}>>>:OpenSSL::Crypto>
)

# L1 增强存储（advanced_storage 系列）暂未纳入构建（见文件头注释），
# 无需 zstd 链接；若未来启用需在此追加 ${ZSTD_LIBRARIES}。

# AIRY_USE_OPENSSL 仅对 PRO 源码构建启用：许可证 RSA 验签只在商业版本
# 需要。OSS 模式（L1+L2）无许可证即 fail-closed 降级为 TRIAL（功能范围
# 与 OSS 构建一致），无需 OpenSSL；排除后静态库不携带 OpenSSL 符号，
# 避免下游（如 Rust TUI 静态链接）承担不必要的链接负担。
if(OpenSSL_FOUND AND NOT MEMORYROVOL_OSS)
    target_compile_definitions(agentrt_memoryrovol PRIVATE AIRY_USE_OPENSSL)
endif()

if(USE_SENTENCE_TRANSFORMERS AND SENTENCE_TRANSFORMERS_FOUND)
    target_link_libraries(agentrt_memoryrovol ${SENTENCE_TRANSFORMERS_LIBRARIES})
endif()

Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
"From data intelligence emerges."

# MemoryRovol 记忆交换算法设计

**版本**: Doc V1.0
**最新**: 2026-05-08
**作者**: 
    - Chen Zhang | SJTU CSC Lab. 
    - Zhixian Zhou | SPHARX Ltd. 
    - Liren Wang | SPHARX Ltd.  

**状态**: 设计草案
**依赖**: MemoryRovol v0.1.0 L1-L4基础架构、分时推理框架
**路径**: `MemoryRovol/docs/memory_swap_design.md`

---

## 1. 问题陈述

### 1.1 存储分层需求

MemoryRovol 的 L1 原始卷以文件系统为存储介质，理论上可容纳任意数量的记忆。但在实际运行中，所有记忆不可能同时保持"热"状态——即同时驻留在活跃索引、缓存和元数据数据库中。随着记忆积累，系统面临三个核心问题：

1. **索引膨胀**: FAISS 向量索引随记忆增长无限扩大，检索延迟退化
2. **缓存污染**: LRU 缓存被低频访问记忆占据，命中率下降
3. **元数据臃肿**: SQLite 元数据数据库行数线性增长，查询变慢

### 1.2 记忆交换的核心思想

借鉴操作系统虚拟内存的分页交换机制，将记忆按访问热度划分为三个存储层级（热/温/冷），在不同层级之间自动迁移记忆数据。热记忆保持全状态驻留，冷记忆仅保留最小索引信息，需要时通过交换（swap-in）恢复到热层。

```
操作系统虚拟内存                MemoryRovol 记忆交换
┌──────────────┐              ┌──────────────────────┐
│ 物理内存(RAM) │  ←→  热层    │ 全状态驻留            │
│              │              │ (FAISS + 缓存 + 元数据) │
├──────────────┤              ├──────────────────────┤
│ 交换分区(Swap)│  ←→  温层    │ 索引驻留，数据按需加载  │
│              │              │ (FAISS + 元数据，无缓存) │
├──────────────┤              ├──────────────────────┤
│ 磁盘文件      │  ←→  冷层    │ 仅文件存储 + 最小索引    │
│              │              │ (L1文件 + 记录ID列表)   │
└──────────────┘              └──────────────────────┘
```

### 1.3 与遗忘机制的区别

| 维度 | 遗忘机制 (Forgetting) | 记忆交换 (Swapping) |
|------|----------------------|---------------------|
| 目的 | 永久删除低价值记忆 | 暂时降级不活跃记忆 |
| 可逆性 | 不可逆（永久删除） | 可逆（swap-in恢复） |
| 触发条件 | Ebbinghaus 衰减 + 重要性阈值 | 访问频率 + 内存压力 |
| 影响范围 | 从系统中移除 | 仅在层级间迁移 |
| 数据安全 | 数据彻底删除 | 数据始终保留在 L1 文件系统 |

两者互补：遗忘负责永久清理，交换负责临时腾挪。

---

## 2. 三层存储架构

### 2.1 层级定义

```
┌─────────────────────────────────────────────────────────────┐
│                        热层 (Hot Tier)                       │
│  ┌──────────┐  ┌──────────┐  ┌──────────┐  ┌────────────┐  │
│  │ L2 FAISS │  │ L2 LRU   │  │ L3 Graph │  │ L1 Metadata│  │
│  │  Index   │  │  Cache   │  │   Node   │  │    Row     │  │
│  └──────────┘  └──────────┘  └──────────┘  └────────────┘  │
│  容量: ~10K 条记忆   延迟: <50ms   条件: 近7天被访问过       │
├─────────────────────────────────────────────────────────────┤
│                        温层 (Warm Tier)                      │
│  ┌──────────┐  ┌──────────────────────────────┐             │
│  │ L2 FAISS │  │        L1 Metadata Row       │             │
│  │  Index   │  │   (importance + timestamps)   │             │
│  └──────────┘  └──────────────────────────────┘             │
│  容量: ~100K 条记忆  延迟: <200ms  条件: 近30天被访问过      │
├─────────────────────────────────────────────────────────────┤
│                        冷层 (Cold Tier)                      │
│  ┌──────────────────────────────────────────────────────┐   │
│  │              L1 File Storage Only                     │   │
│  │  (record_id → 文件路径映射 + 记录ID列表)                │   │
│  └──────────────────────────────────────────────────────┘   │
│  容量: 无上限（仅受磁盘空间限制） 延迟: <2s 条件: 其余所有    │
└─────────────────────────────────────────────────────────────┘
```

### 2.2 各层存储内容

| 层级 | FAISS向量 | LRU缓存 | L3图谱节点 | L1元数据行 | L1文件 |
|------|----------|---------|-----------|-----------|--------|
| 热层 | ✅ 完整 | ✅ 完整 | ✅ 完整 | ✅ 完整 | ✅ |
| 温层 | ✅ 精简索引 | ❌ | ❌ | ✅ 精简 | ✅ |
| 冷层 | ❌ | ❌ | ❌ | ❌ (仅记录列表) | ✅ |

### 2.3 层级容量配置

```c
typedef struct agentos_tier_config {
    uint32_t hot_max_memories;      /* 热层最大记忆数，默认 10000 */
    uint32_t warm_max_memories;     /* 温层最大记忆数，默认 100000 */
    /* 冷层无上限 */
    
    uint64_t hot_access_window_sec; /* 热层访问窗口，默认 604800 (7天) */
    uint64_t warm_access_window_sec;/* 温层访问窗口，默认 2592000 (30天) */
    
    double hot_promotion_threshold; /* 晋升到热层的访问频率阈值 (次/天) */
    double warm_demotion_threshold; /* 降级到温层的访问频率阈值 */
} agentos_tier_config_t;
```

---

## 3. 核心数据结构

### 3.1 记忆层级状态

```c
typedef enum {
    AGENTOS_TIER_HOT  = 0,
    AGENTOS_TIER_WARM = 1,
    AGENTOS_TIER_COLD = 2
} agentos_memory_tier_t;

typedef struct agentos_memory_tier_state {
    char* memory_id;
    agentos_memory_tier_t current_tier;
    
    /* 访问统计（用于晋升/降级决策） */
    uint32_t access_count_total;        /* 总访问次数 */
    uint32_t access_count_window;       /* 当前窗口内访问次数 */
    uint64_t first_access_ns;           /* 首次访问时间 */
    uint64_t last_access_ns;            /* 最近访问时间 */
    uint64_t window_start_ns;           /* 当前统计窗口起始时间 */
    
    /* 交换状态 */
    uint64_t last_swap_ns;              /* 上次交换时间 */
    uint32_t swap_count;                /* 累计交换次数（防抖动） */
    int swap_in_progress;               /* 交换进行中标志 */
    
    /* 质量评分 */
    double importance;                  /* 从 L1 元数据同步 */
    double access_frequency;            /* 访问频率 (次/秒) */
    double swap_score;                  /* 综合交换评分 */
} agentos_memory_tier_state_t;
```

### 3.2 交换管理器

```c
typedef struct agentos_memory_swap_manager {
    agentos_memoryrov_handle_t* handle;          /* MemoryRovol 句柄 */
    agentos_tier_config_t config;                /* 层级配置 */
    
    agentos_memory_tier_state_t* tier_states;    /* 所有记忆的层级状态数组 */
    size_t state_count;
    size_t state_capacity;
    
    /* 各层计数 */
    uint32_t hot_count;
    uint32_t warm_count;
    uint32_t cold_count;
    
    /* 交换统计 */
    uint64_t total_swap_out_count;
    uint64_t total_swap_in_count;
    uint64_t last_maintenance_ns;               /* 上次维护时间 */
    uint64_t maintenance_interval_ns;            /* 维护间隔，默认 3600s */
    
    agentos_mutex_t lock;                       /* 线程安全锁 */
    int shutdown;                               /* 关闭标志 */
} agentos_memory_swap_manager_t;
```

---

## 4. 交换评分算法

### 4.1 综合交换评分公式

每条记忆的综合交换评分决定其目标层级：

$$
S_{swap}(m) = \alpha \cdot F(m) + \beta \cdot R(m) + \gamma \cdot I(m) - \delta \cdot P(m)
$$

其中：

| 符号 | 含义 | 计算公式 | 方向 |
|------|------|---------|------|
| $F(m)$ | 访问频率 | $\frac{\text{access\_count\_window}}{\text{window\_duration\_sec}}$ | ↑ 高频 → 热层 |
| $R(m)$ | 时间新近度 | $e^{-\lambda \cdot (t_{now} - t_{last\_access})}$ | ↑ 新近 → 热层 |
| $I(m)$ | 固有重要性 | 从 L1 元数据 `importance` 字段获取 | ↑ 重要 → 热层 |
| $P(m)$ | 防抖动惩罚 | $\log_2(1 + \text{swap\_count})$ | ↑ 频繁交换 → 稳定 |

权重默认值: $\alpha = 0.4, \beta = 0.3, \gamma = 0.2, \delta = 0.1$

### 4.2 层级判定阈值

```
if   S_swap(m) >= HOT_THRESHOLD  →  热层 (默认阈值: 0.6)
elif S_swap(m) >= WARM_THRESHOLD →  温层 (默认阈值: 0.3)
else                              →  冷层
```

### 4.3 防抖动机制

频繁在层级间振荡的记忆（"抖动"）通过惩罚项 $P(m)$ 抑制：

- 每发生一次层级迁移，`swap_count += 1`
- 惩罚随交换次数对数增长，防止无限惩罚
- 连续 24 小时未再迁移，`swap_count` 衰减为 `max(0, swap_count - 1)`

```
防抖动算法:
  if current_tier != target_tier:
      if swap_count >= MAX_SWAP_OSCILLATION:  // 默认 5
          // 强制稳定在当前层，忽略晋升/降级
          target_tier = current_tier
          schedule_decay()  // 24h后衰减计数
      else:
          execute_swap(memory, target_tier)
          swap_count += 1
```

---

## 5. 交换操作实现

### 5.1 Swap-Out（降级）

将记忆从高层级迁移到低层级：

```
SWAP_OUT_HOT_TO_WARM(memory):
    1. 从 L2 LRU 缓存中逐出该记忆的缓存条目
    2. 从 L3 知识图谱中移除该记忆的实体节点（保留边信息，标记为"虚拟节点"）
    3. 保留 L2 FAISS 精简索引条目（仅保留向量和 ID，移除 payload）
    4. 保留 L1 元数据行（精简字段：仅保留 record_id, importance, timestamps）
    5. 标记 tier_state.current_tier = WARM
    6. hot_count -= 1, warm_count += 1

SWAP_OUT_WARM_TO_COLD(memory):
    1. 从 L2 FAISS 索引中移除该记忆的向量条目
    2. 从 L1 元数据数据库中删除该记忆的行（保留在记录列表中）
    3. 确认 L1 文件系统中记忆文件存在且完整
    4. 将 (record_id, file_path) 写入冷层索引文件
    5. 标记 tier_state.current_tier = COLD
    6. warm_count -= 1, cold_count += 1
```

### 5.2 Swap-In（晋升）

将记忆从低层级恢复到高层级：

```
SWAP_IN_COLD_TO_WARM(memory):
    1. 从 L1 文件系统读取记忆原始数据
    2. 重新计算嵌入向量：embedding = L2_EMBED(memory.data)
    3. 将向量插入 L2 FAISS 精简索引
    4. 在 L1 元数据数据库中重建元数据行（从文件元数据 + 冷层索引恢复）
    5. 标记 tier_state.current_tier = WARM
    6. cold_count -= 1, warm_count += 1

SWAP_IN_WARM_TO_HOT(memory):
    1. 确认 L2 FAISS 索引中向量存在且有效
    2. 将记忆数据加载到 L2 LRU 缓存
    3. 在 L3 知识图谱中重建实体节点（恢复虚拟节点为实体节点）
    4. 恢复 L1 元数据行为完整状态
    5. 标记 tier_state.current_tier = HOT
    6. warm_count -= 1, hot_count += 1
```

### 5.3 冷层检索优化

冷层记忆不在 FAISS 索引中，检索时采用文件遍历 + 元数据过滤：

```
COLD_RETRIEVAL(query, limit):
    1. 读取冷层索引文件 → 获取所有冷记忆的 (record_id, file_path)
    2. 按时间戳 + 重要性排序 → 取 top 候选
    3. 对 top 候选执行 swap-in → 进入温层
    4. 在温层执行正常语义检索
    5. 返回结果
```

冷层检索预期延迟 < 2s（主要开销在文件读取和嵌入计算）。

---

## 6. 维护调度

### 6.1 定期维护任务

交换管理器定期（默认每小时）执行层级维护：

```
MAINTENANCE_CYCLE():
    1. agentos_mutex_lock(manager.lock)
    
    2. /* 统计更新 */
    for each memory in tier_states:
        update access_frequency and recency
        recalculate swap_score
    
    3. /* 容量检查与降级 */
    while hot_count > config.hot_max_memories:
        victim = find_min_swap_score(HOT)
        SWAP_OUT_HOT_TO_WARM(victim)
    
    while warm_count > config.warm_max_memories:
        victim = find_min_swap_score(WARM)
        SWAP_OUT_WARM_TO_COLD(victim)
    
    4. /* 晋升检查 */
    for each memory in WARM tier:
        if memory.swap_score >= HOT_THRESHOLD:
            SWAP_IN_WARM_TO_HOT(memory)
    
    5. /* 冷层定时回访 */
    for each memory in COLD tier:
        if now - memory.last_maintenance_ns > COLD_CHECK_INTERVAL:
            check_cold_memory_relevance(memory)
    
    6. /* 衰减防抖动计数 */
    decay_swap_counts()
    
    7. agentos_mutex_unlock(manager.lock)
```

### 6.2 事件驱动交换

除定期维护外，以下事件触发即时交换：

| 事件 | 触发操作 |
|------|---------|
| 新记忆写入 | 默认进入热层；若热层满则触发一次降级 |
| 记忆被检索访问 | 更新 `access_count_window` 和 `last_access_ns` |
| 热层容量告警 (使用率 > 90%) | 强制降级 `hot_count * 0.1` 条最低分记忆 |
| 内存压力 (> 阈值) | 加速降级，额外降级 20% 热层记忆 |

---

## 7. 与遗忘机制的协同

### 7.1 协同工作流

```
写入记忆 → 进入热层
    ↓
[热层] → 访问频率高 → 保持在热层
    ↓ 访问频率降低
[温层] → 仍有访问 → 保持在温层
    ↓ Ebbinghaus 衰减低于遗忘阈值
[冷层] → 访问频率极低
    ↓ 重要性 < FORGET_THRESHOLD 且 衰减极大
[遗忘] → 永久删除
```

### 7.2 遗忘与交换的交互规则

1. **遗忘优先**: 满足遗忘条件的记忆直接删除，不进入交换流程
2. **交换不替代遗忘**: 冷层记忆不会自动遗忘，遗忘由独立的遗忘引擎触发
3. **遗忘后清理**: 记忆被遗忘后，从所有层级（热/温/冷）的索引中移除

### 7.3 冷层老化策略

冷层记忆按重要性排序，最低重要性的记忆在磁盘空间不足时优先被遗忘：

```c
/* 冷层空间回收 */
if disk_usage > DISK_USAGE_THRESHOLD:  // 默认 80%
    cold_memories_sorted = sort_by_importance(COLD)
    while disk_usage > DISK_USAGE_TARGET:  // 默认 70%
        victim = cold_memories_sorted[0]   // 最低重要性
        FORGET(victim)                     // 触发遗忘，永久删除
```

---

## 8. API 设计

### 8.1 管理器生命周期

```c
/**
 * @brief 创建记忆交换管理器
 * @param handle MemoryRovol 句柄
 * @param config 层级配置（NULL则使用默认值）
 * @param out_manager 输出管理器句柄
 * @return agentos_error_t
 */
agentos_error_t agentos_memory_swap_init(
    agentos_memoryrov_handle_t* handle,
    const agentos_tier_config_t* config,
    agentos_memory_swap_manager_t** out_manager);

/**
 * @brief 销毁记忆交换管理器
 * @param manager 管理器句柄
 */
void agentos_memory_swap_destroy(
    agentos_memory_swap_manager_t* manager);
```

### 8.2 交换操作

```c
/**
 * @brief 手动将记忆迁移到目标层级
 * @param manager 管理器句柄
 * @param memory_id 记忆ID
 * @param target_tier 目标层级
 * @return agentos_error_t
 */
agentos_error_t agentos_memory_swap_migrate(
    agentos_memory_swap_manager_t* manager,
    const char* memory_id,
    agentos_memory_tier_t target_tier);

/**
 * @brief 获取记忆当前层级
 * @param manager 管理器句柄
 * @param memory_id 记忆ID
 * @param out_tier 输出当前层级
 * @return agentos_error_t
 */
agentos_error_t agentos_memory_swap_get_tier(
    agentos_memory_swap_manager_t* manager,
    const char* memory_id,
    agentos_memory_tier_t* out_tier);
```

### 8.3 维护与统计

```c
/**
 * @brief 强制执行一次维护周期
 * @param manager 管理器句柄
 * @return agentos_error_t
 */
agentos_error_t agentos_memory_swap_maintenance(
    agentos_memory_swap_manager_t* manager);

/**
 * @brief 获取交换统计信息（JSON格式）
 * @param manager 管理器句柄
 * @param out_stats 输出统计JSON
 * @return agentos_error_t
 */
agentos_error_t agentos_memory_swap_stats(
    agentos_memory_swap_manager_t* manager,
    char** out_stats);
```

### 8.4 容量查询

```c
/**
 * @brief 获取各层当前记忆数量
 * @param manager 管理器句柄
 * @param out_hot 热层数量
 * @param out_warm 温层数量
 * @param out_cold 冷层数量
 * @return agentos_error_t
 */
agentos_error_t agentos_memory_swap_tier_counts(
    agentos_memory_swap_manager_t* manager,
    uint32_t* out_hot,
    uint32_t* out_warm,
    uint32_t* out_cold);
```

---

## 9. 集成架构

### 9.1 在 MemoryRovol 句柄中的位置

交换管理器作为 MemoryRovol 句柄的可选成员，在 PRO 模式下可用：

```c
struct agentos_memoryrov_handle {
    agentos_layer1_raw_t* l1_raw;
    agentos_layer2_feature_t* l2_feature;
#ifndef MEMORYROVOL_OSS
    agentos_knowledge_graph_t* l3_struct;
    agentos_rule_generator_t* l4_pattern;
    agentos_forgetting_engine_t* forgetting;
    agentos_memory_swap_manager_t* swap_manager;   /* ← 新增 */
    agentos_ts_inference_session_t* ts_session;    /* ← 分时推理 */
#else
    void* l3_struct;
    void* l4_pattern;
    void* forgetting;
    void* swap_manager;
    void* ts_session;
#endif
    agentos_raw_metadata_db_t* meta_db;
    int initialized;
};
```

### 9.2 初始化时序

```
agentos_memoryrov_init():
    ├─ 1. agentos_layer1_raw_create_async()     // L1
    ├─ 2. agentos_layer2_feature_create()       // L2
    ├─ 3. agentos_knowledge_graph_create()      // L3  (PRO only)
    ├─ 4. agentos_rule_generator_create()       // L4  (PRO only)
    ├─ 5. agentos_forgetting_create()           // Forgetting
    ├─ 6. agentos_memory_swap_init()            // Swap  ← 新增
    └─ 7. agentos_raw_metadata_db_create()      // Meta DB
```

### 9.3 与 agentos_memoryrov_evolve() 的集成

演化操作触发后，交换管理器执行一次维护：

```c
agentos_error_t agentos_memoryrov_evolve(handle, force) {
    // ... 现有的 L4 模式挖掘 ...
    // ... 现有的遗忘裁剪 ...
    
#ifndef MEMORYROVOL_OSS
    if (handle->swap_manager) {
        agentos_memory_swap_maintenance(handle->swap_manager);
    }
#endif
}
```

---

## 10. 性能分析

### 10.1 各层检索性能

| 层级 | 检索延迟 | 索引范围 | 典型命中率 |
|------|---------|---------|-----------|
| 仅热层 | < 50ms | ~10K | 85% |
| 热 + 温 | < 200ms | ~110K | 95% |
| 热 + 温 + 冷 | < 2s | 无上限 | 99% |

### 10.2 空间收益

假设每条记忆平均 4KB 原始数据 + 768维 float32 向量 (3KB) + 元数据 (1KB)：

| 记忆数量 | 无交换 | 有交换（热10K + 温100K + 冷剩余） | 节省 |
|---------|--------|----------------------------------|------|
| 100K | ~800MB (全热) | ~110MB (热温) + 冷存储文件 | 86% |
| 1M | ~8GB (全热) | ~110MB (热温) + 冷存储文件 | 98.6% |
| 10M | ~80GB (全热) | ~110MB (热温) + 冷存储文件 | 99.8% |

### 10.3 交换操作开销

| 操作 | 时间 | 说明 |
|------|------|------|
| Hot → Warm | ~1ms | 主要是缓存逐出和元数据精简 |
| Warm → Cold | ~5ms | FAISS 索引删除 + 元数据删除 |
| Cold → Warm | ~100ms | 文件读取 + 嵌入计算 + FAISS 插入 |
| Warm → Hot | ~10ms | 缓存填充 + L3 节点重建 |

---

## 11. 安全保障

### 11.1 数据完整性

- Swap-out 前校验 L1 文件完整性（CRC32）
- Swap-in 后比对数据指纹，确保未被篡改
- 交换操作记录完整审计日志

### 11.2 并发安全

- 所有层级迁移操作在 `agentos_mutex_lock(manager.lock)` 保护下执行
- `swap_in_progress` 标志防止同一条记忆并发交换
- 热层检索与交换降级可并发（读取不阻塞写入）

### 11.3 故障恢复

- 交换操作设计为幂等：重复执行同一迁移不产生副作用
- 管理器初始化时扫描各层状态，自动修复不一致的记忆（如热层索引有但标记为冷层）
- 冷层索引文件定期备份

---

## 12. 配置参数汇总

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `HOT_MAX_MEMORIES` | 10000 | 热层容量上限 |
| `WARM_MAX_MEMORIES` | 100000 | 温层容量上限 |
| `HOT_ACCESS_WINDOW_SEC` | 604800 | 热层访问窗口（7天） |
| `WARM_ACCESS_WINDOW_SEC` | 2592000 | 温层访问窗口（30天） |
| `HOT_THRESHOLD` | 0.6 | 热层交换评分阈值 |
| `WARM_THRESHOLD` | 0.3 | 温层交换评分阈值 |
| `MAINTENANCE_INTERVAL_SEC` | 3600 | 维护周期（1小时） |
| `MAX_SWAP_OSCILLATION` | 5 | 防抖动最大振荡次数 |
| `DISK_USAGE_THRESHOLD` | 0.8 | 磁盘使用率触发冷层回收 |
| `DISK_USAGE_TARGET` | 0.7 | 冷层回收目标磁盘使用率 |
| `COLD_CHECK_INTERVAL_SEC` | 86400 | 冷层定时回访间隔（24小时） |
| `ALPHA` (访问频率权重) | 0.4 | 交换评分权重 |
| `BETA` (时间新近度权重) | 0.3 | 交换评分权重 |
| `GAMMA` (重要性权重) | 0.2 | 交换评分权重 |
| `DELTA` (防抖动惩罚权重) | 0.1 | 交换评分权重 |

---

## 13. 路线图

| 版本 | 里程碑 | 内容 |
|------|--------|------|
| v0.1.0 | 基础三层架构 | Hot/Warm/Cold 三层定义 + 定期维护 + 基本 swap-in/out |
| v0.1.5 | 防抖动 | 振荡检测 + 对数惩罚 + 衰减机制 |
| v0.2.0 | 事件驱动 | 内存压力触发 + 容量告警触发 + 即时交换 |
| v0.2.5 | 冷层优化 | 冷层批量检索 + 预取 swap-in + 增量索引 |
| v0.3.0 | 冷层老化 | 磁盘空间回收 + 冷层自动遗忘 |

---

## 参考文献

1. Tanenbaum, A. S., & Bos, H. (2015). *Modern Operating Systems* (4th ed.). Pearson. — 虚拟内存分页交换理论
2. Denning, P. J. (1968). The working set model for program behavior. *CACM*, 11(5), 323-333.
3. O'Neil, E. J., O'Neil, P. E., & Weikum, G. (1993). The LRU-K page replacement algorithm. *SIGMOD 1993*.
4. Ebbinghaus, H. (1885). *Memory: A Contribution to Experimental Psychology*.
5. 记忆卷载系统架构详解. MemoryRovol Docs V2.0, 2026-04-27.
6. MemoryRovol 分时推理框架设计. MemoryRovol Docs V1.0, 2026-05-08.

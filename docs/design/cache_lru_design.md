Copyright (c) 2025-2026 SPHARX Ltd. All Rights Reserved.
"From data intelligence emerges."

# MemoryRovol LRU 缓存算法设计

**版本**: v1.0.0
**日期**: 2026-06-10
**状态**: 设计定稿（与 src/retrieval/cache.c 实现一致）
**路径**: OpenAirymax/MemoryRovol/docs/design/cache_lru_design.md

## 1. 问题陈述

### 1.1 缓存在检索中的作用

MemoryRovol 的检索缓存位于检索热路径上。当用户重复查询相同或相似内容时：

1. **避免重复 FAISS 搜索**: 向量检索涉及大量浮点运算，缓存可跳过这一步
2. **降低 LLM 调用**: 缓存命中可跳过后续的交叉编码器重排序
3. **减少元数据查询**: 缓存的结果 ID 可直接用于后续数据获取

### 1.2 核心设计目标

- O(1) 查找（哈希表 + 双向链表）
- TTL 过期自动清理
- 容量限制 + LRU 淘汰策略
- 性能统计（命中率监控）

---

## 2. 数据结构

### 2.1 双向链表 + 哈希表

```
哈希表 (O(1) 查找)
┌───┬───┬───┬───┬───┐
│ 0 │ 1 │ 2 │ 3 │ 4 │   ht_nodes[hash(key)]
└─┬─┴───┴───┴─┬─┴───┘
  │            │
  ▼            ▼
┌─────────┐  ┌─────────┐
│ key="abc"│  │ key="xyz"│
│ results  │  │ results  │
│ ttl/ts   │  │ ttl/ts   │
└─┬───┬───┘  └─┬───┬───┘
  │   ▲        │   ▲
  ▼   │        ▼   │
┌─────────────────────────┐
│ head ←→ node ←→ ... → tail │  (LRU 链表，双向)
└─────────────────────────┘
```

- **哈希表**: djb2 哈希 + 开放寻址，O(1) 查找
- **双向链表**: 维护 LRU 顺序，O(1) 移动到头/移除尾
- **负载因子**: 0.5（哈希表大小为缓存容量的 2 倍）

### 2.2 节点结构

```c
typedef struct cache_node
{
    char              *key;          // djb2 哈希的十六进制字符串
    char             **result_ids;   // 缓存的检索结果 ID 数组
    size_t             result_count; // 结果数量
    uint64_t           timestamp;    // 最近使用时间戳（纳秒）
    uint64_t           created_at;   // 创建时间戳（用于 TTL）
    uint32_t           access_count; // 访问计数（LFU 辅助）
    uint32_t           ttl_seconds;  // 生存时间（0=永不过期）
    struct cache_node *next;         // LRU 链表后向
    struct cache_node *prev;         // LRU 链表前向
} cache_node_t;
```

---

## 3. 淘汰策略

### 3.1 LRU（最近最少使用）

核心原则：最近被访问的保留，最久未被访问的淘汰。

```
访问时: move_to_head(node)  // O(1)
        ┌── head ──┐         ┌── tail ──┐
访问前:  A ← B ← C ← D       E ← F ← G
访问 D:  D ← A ← B ← C       E ← F ← G   (D 移到头部)
淘汰时:  移除 tail            (G 被淘汰)
```

#### move_to_head 实现

```c
static void move_to_head(cache_node_t *node, agentrt_retrieval_cache_t *cache)
{
    if (node == cache->head) return;  // 已在头部

    // 从链表中摘除
    if (node->prev) node->prev->next = node->next;
    if (node->next) node->next->prev = node->prev;
    if (cache->tail == node) cache->tail = node->prev;

    // 插入头部
    node->next = cache->head;
    node->prev = NULL;
    if (cache->head) cache->head->prev = node;
    cache->head = node;
    if (!cache->tail) cache->tail = node;
}
```

### 3.2 TTL 过期淘汰

每个缓存条目有独立的 TTL（默认 3600 秒）：

```
TTL 检查: if (now - created_at >= ttl_seconds)
              → 删除条目（不等待 LRU 淘汰）
```

在 `cache_get` 时检查过期，惰性删除：

```c
uint64_t age_sec = (now - node->created_at) / 1000000000ULL;
if (age_sec >= node->ttl_seconds)
{
    cache_ht_remove(cache, node);  // 从哈希表移除
    // 从链表摘除
    // 释放内存
    cache->current_size--;
    node = NULL;  // 视为未命中
}
```

### 3.3 LFU 辅助（可选）

`access_count` 字段记录了每个缓存条目的访问次数。当 `enable_lfu = 1` 时（目前未在淘汰逻辑中使用，预留扩展）：

未来可扩展为 LRU + LFU 混合淘汰：
- 当缓存满时，综合 `timestamp`（新近度）和 `access_count`（频率）选择淘汰目标
- 类似 Redis 的 `allkeys-lfu` 策略

---

## 4. 哈希表设计

### 4.1 djb2 哈希

```c
static unsigned long hash_key(const char *str)
{
    unsigned long hash = 5381;
    int c;
    while ((c = *str++))
        hash = ((hash << 5) + hash) + c;  // hash * 33 + c
    return hash;
}
```

djb2 是 Bernstein 提出的经典哈希函数，特点：
- 简单高效（每字节 1 次移位 + 2 次加法）
- 分布均匀（在实际数据上表现接近随机）
- 对短字符串（32 字符的十六进制 key）足够

### 4.2 开放寻址 + 线性探测

```
插入: probe = hash(key) & mask
       while (ht_nodes[probe] != NULL)
           probe = (probe + 1) & mask
       ht_nodes[probe] = node

查找: probe = hash(key) & mask
       start = probe
       while (ht_nodes[probe] != NULL)
           if (strcmp(ht_nodes[probe]->key, key) == 0)
               return ht_nodes[probe]  // 命中
           probe = (probe + 1) & mask
           if (probe == start) break   // 表满
       return NULL  // 未命中
```

#### 删除（tombstone-free 回填）

开放寻址的删除不能简单置 NULL（会破坏探测链）。使用回填策略：

```c
static void cache_ht_remove(agentrt_retrieval_cache_t *c, cache_node_t *n)
{
    // 找到并置 NULL
    ht_nodes[p] = NULL;

    // 回填后续元素
    size_t nx = (p + 1) & mask;
    while (ht_nodes[nx])
    {
        cache_node_t *rn = ht_nodes[nx];
        ht_nodes[nx] = NULL;
        cache_ht_insert(c, rn);  // 重新插入到正确位置
        nx = (nx + 1) & mask;
    }
}
```

---

## 5. 性能统计

### 5.1 EMA 平滑平均访问时间

使用指数移动平均（EMA）平滑瞬时访问时间：

$$
\bar{t}_{new} = \alpha \cdot t_{elapsed} + (1 - \alpha) \cdot \bar{t}_{old}
$$

其中 α = 0.1：

```c
double alpha = 0.1;
cache->stats.avg_access_time_ns =
    alpha * (double) elapsed + (1.0 - alpha) * cache->stats.avg_access_time_ns;
```

#### 为什么使用 EMA 而非简单平均

- **简单平均**: $\bar{t} = \frac{1}{N}\sum t_i$，需要存储所有历史值或维护累加和
- **EMA**: 仅需存储当前估计值，O(1) 更新
- **α = 0.1**: 约 10 次访问后当前估计主要由新数据主导（$(1-0.1)^{10} \approx 0.35$）

### 5.2 命中率计算

$$
\text{hit\_rate} = \frac{\text{hits}}{\text{hits} + \text{misses}}
$$

每次访问后实时更新，可通过 `agentrt_retrieval_cache_get_stats()` 查询。

### 5.3 统计指标

| 指标 | 含义 | 告警阈值 |
|------|------|---------|
| hit_rate | 缓存命中率 | < 30% 需关注 |
| avg_access_time_ns | 平均访问延迟 | > 10μs 需优化 |
| evictions | 淘汰次数 | 频繁表示容量不足 |
| expirations | TTL 过期次数 | 频繁表示 TTL 太短 |

---

## 6. 在项目中的运行机制

### 6.1 缓存查询流程

```
agentrt_retrieval_cache_get(cache, query, &results, &count)
    │
    ├─ 1. 将 query 哈希为 key (djb2 → 32-char hex)
    │
    ├─ 2. O(1) 哈希表查找
    │
    ├─ 3. TTL 检查（惰性过期）:
    │     ├─ 未过期 → 命中，move_to_head，复制结果，返回 SUCCESS
    │     └─ 已过期 → 删除条目，视为未命中，返回 ENOENT
    │
    └─ 4. 更新统计 (EMA 延迟 + 命中率)
```

### 6.2 缓存写入流程

```
agentrt_retrieval_cache_put(cache, query, result_ids, count)
    │
    ├─ 1. 将 query 哈希为 key
    │
    ├─ 2. O(1) 哈希表查找:
    │     ├─ 已存在 → 更新结果 + move_to_head
    │     └─ 不存在 → 创建新节点
    │
    ├─ 3. 插入链表头部 + 哈希表
    │
    └─ 4. 容量检查:
          if current_size > max_size:
              移除 tail（最久未用）
              O(1) 链表操作 + O(1) 哈希表移除
```

### 6.3 周期性清理

```c
agentrt_retrieval_cache_purge_expired(cache, &cleared_count)
    // 全量遍历链表，清除所有 TTL 过期条目
```

建议在检索空闲期（如每小时一次）调用，主动清理过期条目。

---

## 7. 性能分析

| 操作 | 时间复杂度 | 说明 |
|------|-----------|------|
| cache_get (命中) | O(1) | 哈希查找 + 链表移动 |
| cache_get (未命中) | O(1) | 哈希查找失败 |
| cache_get (过期) | O(1) + 回填 | 删除 + 回填后续元素 |
| cache_put (新) | O(1) | 插入哈希 + 链表头 |
| cache_put (更新) | O(1) | 哈希查找 + 更新 |
| cache_put (触发淘汰) | O(1) | 移除 tail + 哈希删除 |
| purge_expired | O(N) | N=当前条目数 |

---

## 8. 配置参数

| 参数 | 默认值 | 说明 |
|------|--------|------|
| max_size | 用户指定 | 最大缓存条目数 |
| default_ttl | 3600s | 默认 TTL（1 小时） |
| enable_stats | 1 | 启用性能统计 |
| enable_lfu | 0 | 启用 LFU 辅助（预留） |
| CACHE_HT_LOAD_FACTOR | 0.5 | 哈希表负载因子 |

---

## 9. 与 Redis LRU 的对比

| 特性 | MemoryRovol LRU | Redis LRU |
|------|----------------|-----------|
| 淘汰精度 | 精确（始终淘汰 tail） | 近似（采样 N 个键） |
| 数据结构 | 双向链表 + 哈希表 | 双向链表 + 字典 |
| TTL | 惰性删除 | 惰性 + 定期删除 |
| 内存开销/条目 | ~64 字节 + 结果数据 | ~48 字节 |
| 线程安全 | agentrt_mutex | 单线程（IO 多路复用） |

---

## 10. 参考文献

1. O'Neil, E. J., O'Neil, P. E., & Weikum, G. (1993). The LRU-K page replacement algorithm for database disk buffering. *SIGMOD 1993*. — LRU-K 理论基础
2. Megiddo, N., & Modha, D. S. (2003). ARC: A self-tuning, low overhead replacement cache. *FAST 2003*. — 自适应缓存替换
3. Redis Documentation. (2024). *LRU Cache Eviction*. — 工业级 LRU 实现参考
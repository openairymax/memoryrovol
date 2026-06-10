Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
"From data intelligence emerges."

# MemoryRovol TimeSliceInfer 框架设计

**最新**: 2026-05-08
**状态**: 设计草案
**路径**: OpenAirymax/MemoryRovol/docs/time_slicing_design.md
**作者**: 
    - Chen Zhang、Zhixian Zhou、Liren Wang

## 1. 问题陈述

### 1.1 核心矛盾

MemoryRovol 的设计目标是实现"无限上下文"记忆系统，但实际运行中面临一个根本性约束：**LLM 推理的上下文窗口长度有限**。当记忆积累超过上下文窗口容量时，系统必须在有限的窗口内决定加载哪些记忆、忽略哪些记忆。

当前 v0.1.0 系统的检索模式是一次性将所有相关记忆加载到上下文中，这在记忆量超过窗口容量时会导致：
- 最旧记忆被截断丢失
- 检索结果无法完整呈现
- 长程依赖关系断裂

### 1.2 TimeSliceInfer 的核心思想

TimeSliceInfer 框架将单次"全量加载→推理"的原子操作，分解为多个时间片上的**渐进式加载→增量推理→状态传递**的流水线。每一时间片处理一个记忆子集，时间片之间通过**推理状态向量**传递上下文连续性。

```
传统推理：
  [记忆1, 记忆2, ..., 记忆N] → LLM → 结果
  ↑________________________↑
        一次全量加载

TimeSliceInfer：
  [记忆集1] → LLM → 状态1 → [记忆集2] → LLM → 状态2 → ... → 最终结果
  时间片T1              时间片T2              时间片TN
```

### 1.3 设计范围

本文档定义 TimeSliceInfer 框架的：
- 核心数据结构与状态机
- 时间片调度算法
- 记忆优先级排序策略
- 与现有四层架构的集成点
- API 接口规范

实现不在此文档范围内，分配到 v0.1.0 路线图。

---

## 2. 系统架构

### 2.1 TimeSliceInfer 在 MemoryRovol 中的位置

```
┌─────────────────────────────────────────────────────────┐
│                    MemoryRovol                          │
├─────────────────────────────────────────────────────────┤
│  ┌────────────────────────────────────────────────────┐ │
│  │           Time-Slicing Inference                   │ │  ← 新增
│  │  ┌──────────┐  ┌──────────┐  ┌─────────────────┐   │ │
│  │  │  Slice   │  │ Priority │  │   Inference     │   │ │
│  │  │Scheduler │→ │  Queue   │→ │   State Mgr     │   │ │
│  │  └──────────┘  └──────────┘  └─────────────────┘   │ │
│  └───────────────────────↑────────────────────────────┘ │
│                          │ 调用                         │
│  ┌────────────────────────────────────────────────────┐ │
│  │              L4 Pattern Layer                      │ │
│  │  ┌──────────┐  ┌──────────┐  ┌─────────────────┐   │ │
│  │  │Topology  │  │  HDBSCAN │  │   Rule          │   │ │
│  │  │Analysis  │  │Clustering│  │   Generator     │   │ │
│  │  └──────────┘  └──────────┘  └─────────────────┘   │ │
│  └────────────────────────────────────────────────────┘ │
│                           ↑                             │
│  ┌────────────────────────────────────────────────────┐ │
│  │              L3 Structure Layer                    │ │
│  │  ┌──────────┐  ┌──────────┐  ┌─────────────────┐   │ │
│  │  │  Bind    │  │ Relation │  │   Temporal      │   │ │
│  │  │ Operator │  │ Encoder  │  │   Encoder       │   │ │
│  │  └──────────┘  └──────────┘  └─────────────────┘   │ │
│  └────────────────────────────────────────────────────┘ │
│                           ↑                             │
│  ┌────────────────────────────────────────────────────┐ │
│  │              L2 Feature Layer                      │ │
│  │  ┌──────────┐  ┌──────────┐  ┌─────────────────┐   │ │
│  │  │ Embedder │  │   FAISS  │  │    LRU Cache    │   │ │
│  │  │          │→ │  Index   │→ │                 │   │ │
│  │  └──────────┘  └──────────┘  └─────────────────┘   │ │
│  └────────────────────────────────────────────────────┘ │
│                           ↑                             │
│  ┌────────────────────────────────────────────────────┐ │
│  │               L1 Raw Layer                         │ │
│  │  ┌──────────┐  ┌──────────┐  ┌─────────────────┐   │ │
│  │  │  File    │  │ Metadata │  │   Async Write   │   │ │
│  │  │ Storage  │← │  SQLite  │← │   Thread Pool   │   │ │
│  │  └──────────┘  └──────────┘  └─────────────────┘   │ │
│  └────────────────────────────────────────────────────┘ │
│                                                         │
│  ┌────────────────────────────────────────────────────┐ │
│  │           Retrieval & Forgetting                   │ │
│  │  ┌──────────┐  ┌──────────┐  ┌─────────────────┐   │ │
│  │  │Attractor │  │  Mount   │  │   Ebbinghaus    │   │ │
│  │  │ Network  │  │  Context │← │   Forgetting    │←──┼─│─ 遗忘权重影响分时优先级
│  │  └──────────┘  └──────────┘  └─────────────────┘   │ │
│  └────────────────────────────────────────────────────┘ │
└─────────────────────────────────────────────────────────┘
```

### 2.2 核心组件

| 组件 | 职责 | 对应源文件（规划） |
|------|------|-------------------|
| SliceScheduler | 时间片划分与调度 | `src/inference/scheduler.c` |
| PriorityQueue | 记忆优先级排序 | `src/inference/priority_queue.c` |
| InferenceState | 跨时间片状态管理 | `src/inference/state_mgr.c` |
| ContextBudget | 上下文窗口预算分配 | `src/inference/budget.c` |

---

## 3. 核心数据结构

### 3.1 时间片 (TimeSlice)

```c
typedef struct agentos_time_slice {
    uint32_t slice_id;              /* 时间片序号（从0递增） */
    uint32_t max_tokens;            /* 本时间片的token预算上限 */
    uint32_t used_tokens;           /* 已使用的token数 */
    char** memory_ids;              /* 本时间片包含的记忆ID列表 */
    size_t memory_count;            /* 记忆数量 */
    double priority_threshold;      /* 本时间片的优先级阈值 */
    uint64_t start_time_ns;         /* 时间片开始时间（纳秒） */
    uint64_t deadline_ns;           /* 时间片截止时间 */
    int is_final;                   /* 是否为最后一个时间片 */
} agentos_time_slice_t;
```

### 3.2 推理状态向量 (InferenceState)

时间片之间传递的核心结构，封装跨时间片的上下文连续性：

```c
typedef struct agentos_inference_state {
    char* summary_embedding;        /* 已处理记忆的摘要嵌入向量 */
    size_t embedding_dim;           /* 嵌入维度 */
    uint32_t processed_count;       /* 已处理记忆总数 */
    uint32_t current_depth;         /* 当前推理深度（时间片层数） */
    double confidence;              /* 当前推理置信度 (0.0-1.0) */
    char* intermediate_conclusion;  /* 中间结论（自由文本） */
    
    /* 回溯栈：支持回退到之前的时间片 */
    struct agentos_inference_state* prev_state;
    uint32_t max_depth;             /* 最大允许深度 */
} agentos_inference_state_t;
```

### 3.3 记忆优先级条目

```c
typedef struct agentos_memory_priority {
    char* memory_id;                /* 记忆ID */
    double priority_score;          /* 综合优先级分数 (0.0-1.0) */
    double relevance;               /* 与查询的语义相关性 */
    double recency;                 /* 时间新鲜度（基于 Ebbinghaus 衰减） */
    double importance;              /* 记忆重要性评分 */
    double structural_weight;       /* 结构层关系权重（来自L3知识图谱） */
    uint32_t access_count;          /* 历史访问次数 */
    uint64_t last_access_ns;        /* 最近访问时间 */
} agentos_memory_priority_t;
```

### 3.4 TimeSliceInfer 会话

```c
typedef struct agentos_ts_inference_session {
    char* session_id;               /* 会话唯一标识 */
    char* query;                    /* 原始查询文本 */
    char* query_embedding;          /* 查询嵌入向量 */
    size_t embedding_dim;
    
    agentos_memory_priority_t* priority_queue;  /* 优先队列 */
    size_t queue_size;
    size_t queue_capacity;
    
    agentos_time_slice_t* current_slice;        /* 当前时间片 */
    agentos_inference_state_t* state;           /* 当前推理状态 */
    
    uint32_t max_slices;            /* 最大时间片数 */
    uint32_t total_token_budget;    /* 总token预算 */
    uint32_t remaining_budget;      /* 剩余预算 */
    
    uint64_t created_at_ns;
    uint64_t timeout_ns;            /* 会话超时时间 */
    
    /* 回调 */
    void* llm_context;              /* LLM 调用上下文 */
} agentos_ts_inference_session_t;
```

---

## 4. 优先级排序算法

### 4.1 综合优先级公式

每条候选记忆的综合优先级分数由四个维度加权合成：

$$
P(m) = w_r \cdot R(m, q) + w_t \cdot T(m) + w_i \cdot I(m) + w_s \cdot S(m, q)
$$

其中：

| 符号 | 含义 | 来源 | 取值范围 |
|------|------|------|---------|
| $R(m, q)$ | 语义相关性 | L2 FAISS 余弦相似度 | $[0, 1]$ |
| $T(m)$ | 时间新鲜度 | L1 元数据 + Ebbinghaus 衰减 | $[0, 1]$ |
| $I(m)$ | 固有重要性 | L1 元数据 `importance` 字段 | $[0, 1]$ |
| $S(m, q)$ | 结构关联度 | L3 知识图谱路径权重 | $[0, 1]$ |
| $w_r, w_t, w_i, w_s$ | 维度权重 | 可配置，默认均等 $(0.25)$ | $\sum w = 1$ |

### 4.2 时间新鲜度 $T(m)$

基于艾宾浩斯遗忘曲线，将距上次访问的时间间隔映射为新鲜度：

$$
T(m) = e^{-\lambda \cdot \Delta t}
$$

其中 $\Delta t$ 是距上次访问的时间（天），$\lambda$ 是衰减率（默认 $0.1$，由 `forgetting.h` 的 `forget_lambda` 配置）。

### 4.3 结构关联度 $S(m, q)$

基于 L3 知识图谱中查询相关实体与记忆实体的最短路径权重：

$$
S(m, q) = \frac{1}{1 + d_{graph}(E_q, E_m)}
$$

其中 $d_{graph}(E_q, E_m)$ 是知识图谱中查询实体 $E_q$ 与记忆实体 $E_m$ 的最短路径长度。无连接时 $S(m, q) = 0$。

### 4.4 优先级队列操作

```
PUSH:  O(log n)  — 二叉堆插入
POP:   O(log n)  — 取出最高优先级记忆
PEEK:  O(1)      — 查看最高优先级（不出队）
UPDATE: O(n)     — 某记忆的优先级变化时重新堆化
```

---

## 5. 时间片调度算法

### 5.1 静态分片（初始版本 v0.1.0）

每个时间片分配固定 token 预算，按优先级从队列中取记忆填满预算：

```
算法: STATIC_SLICE_SCHEDULE
输入: session, token_budget_per_slice
输出: 时间片序列

1.  while session.remaining_budget > 0 AND queue not empty:
2.      slice = new TimeSlice(id = next_id, max_tokens = MIN(budget_per_slice, remaining))
3.      while slice.used_tokens < slice.max_tokens AND queue not empty:
4.          mem = queue.POP()
5.          tokens = ESTIMATE_TOKENS(mem)  // 基于 L1 元数据的 data_len 估算
6.          if slice.used_tokens + tokens <= slice.max_tokens:
7.              slice.memory_ids.append(mem.id)
8.              slice.used_tokens += tokens
9.          else:
10.             queue.PUSH(mem)  // 放回队列，留给下一个时间片
11.             break
12.     yield slice
13.     remaining_budget -= slice.used_tokens
```

### 5.2 Token 估算

```
ESTIMATE_TOKENS(memory):
    // 粗略估计：中文约 1.5 字符/token，英文约 4 字符/token
    // 精确估计需调用 tokenizer
    return CEIL(memory.data_len / CHARS_PER_TOKEN)
```

默认 `CHARS_PER_TOKEN = 3`（中英文混合平均）。

### 5.3 动态自适应分片（v0.2.0）

根据每个时间片推理后的置信度变化，动态调整后续时间片的 token 预算：

```
算法: ADAPTIVE_SLICE_SCHEDULE
输入: session, initial_budget_per_slice
输出: 时间片序列

1.  budget = initial_budget_per_slice
2.  while session.remaining_budget > 0 AND queue not empty:
3.      slice = new TimeSlice(max_tokens = MIN(budget, remaining))
4.      // ... 填充记忆（同静态算法）...
5.      yield slice
6.      
7.      // 自适应调整
8.      conf_delta = state.confidence - prev_confidence
9.      if conf_delta < CONFIDENCE_STALL_THRESHOLD:     // 置信度提升不明显
10.         budget = budget * 1.5                        // 增加预算以获取更多信息
11.     else if conf_delta > CONFIDENCE_SATURATION:      // 置信度已饱和
12.         budget = budget * 0.5                        // 减少预算，提前终止
```

### 5.4 提前终止条件

以下任一条件满足时提前结束分时：

1. **置信度饱和**: `state.confidence > CONFIDENCE_SATURATION_THRESHOLD` (默认 0.95)
2. **预算耗尽**: `session.remaining_budget == 0`
3. **队列为空**: 所有候选记忆已处理
4. **超时**: `current_time > session.timeout_ns`

---

## 6. 推理状态传递机制

### 6.1 状态传递链

时间片 $i$ 的推理结果通过以下方式传递给时间片 $i+1$：

```
时间片i的LLM调用:
  System Prompt: {system_prompt}
  Context: {state_i.summary_embedding的解码文本}
  Memories: {slice_i.memory_ids的解码内容}
  Query: {session.query}
  → LLM 输出: {conclusion_i, confidence_i, key_points_i}

状态更新:
  state_{i+1}.summary_embedding = EMBED(conclusion_i + key_points_i)
  state_{i+1}.processed_count = state_i.processed_count + slice_i.memory_count
  state_{i+1}.confidence = confidence_i
  state_{i+1}.intermediate_conclusion = conclusion_i
  state_{i+1}.current_depth = i + 1
```

### 6.2 摘要嵌入压缩

为避免摘要文本随时间片累积增长，每一时间片生成的中间结论被重新嵌入为固定维度向量：

$$
\mathbf{s}_{i+1} = \Phi\left(\text{conclusion}_i \oplus \text{key\_points}_i\right)
$$

其中 $\Phi$ 是 L2 嵌入模型，$\oplus$ 表示文本拼接。$\mathbf{s}_{i+1}$ 维度固定为 L2 配置的 `embedding_dim`（默认 768）。

### 6.3 回溯机制

如果某时间片的置信度显著低于前一时间片，系统可以回溯：

```
if state_i.confidence < state_{i-1}.confidence - BACKTRACK_THRESHOLD:
    // 新加载的记忆导致了困惑，回退并调整
    state_i = state_{i-1}
    // 将该时间片的记忆重新入队，但降低优先级
    for each mem in slice_i.memory_ids:
        mem.priority_score *= PENALTY_FACTOR  // 默认 0.5
        queue.PUSH(mem)
```

---

## 7. API 设计

### 7.1 会话管理

```c
/**
 * @brief 创建 TimeSliceInfer 会话
 * @param query 查询文本
 * @param max_slices 最大时间片数
 * @param total_token_budget 总token预算
 * @param timeout_ms 超时时间（毫秒），0表示无超时
 * @param llm_ctx LLM调用上下文（由CoreLoopThree提供）
 * @param handle MemoryRovol句柄
 * @param out_session 输出会话句柄
 * @return agentos_error_t
 */
agentos_error_t agentos_ts_inference_create(
    const char* query,
    uint32_t max_slices,
    uint32_t total_token_budget,
    uint32_t timeout_ms,
    void* llm_ctx,
    agentos_memoryrov_handle_t* handle,
    agentos_ts_inference_session_t** out_session);

/**
 * @brief 销毁 TimeSliceInfer 会话
 */
void agentos_ts_inference_destroy(
    agentos_ts_inference_session_t* session);
```

### 7.2 分时迭代

```c
/**
 * @brief 获取下一个时间片的记忆ID列表
 * @param session 会话句柄
 * @param out_slice 输出时间片信息（调用者无需释放，会话内管理）
 * @return AGENTOS_SUCCESS: 有更多时间片
 *         AGENTOS_DONE: 所有时间片已完成
 *         AGENTOS_ETIMEDOUT: 会话超时
 */
agentos_error_t agentos_ts_inference_next_slice(
    agentos_ts_inference_session_t* session,
    agentos_time_slice_t** out_slice);

/**
 * @brief 提交当前时间片的推理结果，推进状态
 * @param session 会话句柄
 * @param conclusion 当前时间片的推理结论
 * @param confidence 推理置信度
 * @param key_points 关键发现点（可选）
 * @return agentos_error_t
 */
agentos_error_t agentos_ts_inference_submit(
    agentos_ts_inference_session_t* session,
    const char* conclusion,
    double confidence,
    const char* key_points);
```

### 7.3 结果获取

```c
/**
 * @brief 获取最终推理结果
 * @param session 会话句柄
 * @param out_conclusion 输出最终结论
 * @param out_confidence 输出最终置信度
 * @param out_slices_used 输出使用的时间片数
 * @return agentos_error_t
 */
agentos_error_t agentos_ts_inference_result(
    agentos_ts_inference_session_t* session,
    char** out_conclusion,
    double* out_confidence,
    uint32_t* out_slices_used);
```

### 7.4 优先级权重配置

```c
/**
 * @brief 设置优先级计算的维度权重
 * @param session 会话句柄
 * @param w_relevance 语义相关性权重
 * @param w_recency 时间新鲜度权重
 * @param w_importance 重要性权重
 * @param w_structure 结构关联度权重
 * @return agentos_error_t（权重之和不为1.0时返回AGENTOS_EINVAL）
 */
agentos_error_t agentos_ts_inference_set_weights(
    agentos_ts_inference_session_t* session,
    double w_relevance,
    double w_recency,
    double w_importance,
    double w_structure);
```

---

## 8. 与 CoreLoopThree 的集成

### 8.1 调用时序

```
CoreLoopThree Phase 2 (认知层):
  │
  ├─ 1. memory_query(query) → 获取初始候选记忆ID列表
  │
  ├─ 2. agentos_ts_inference_create(query, ...) → 创建分时会话
  │
  ├─ 3. LOOP:
  │       agentos_ts_inference_next_slice() → 获取当前时间片的记忆
  │       memory_mount(memory_ids) → 挂载记忆到工作上下文
  │       LLM.infer(context + memories + query) → 推理
  │       agentos_ts_inference_submit(conclusion, confidence)
  │       IF return != AGENTOS_SUCCESS: BREAK
  │
  └─ 4. agentos_ts_inference_result() → 获取最终结论
```

### 8.2 与记忆进化委员会的关系

记忆进化委员会（CoreLoopThree Phase 3）可以利用 TimeSliceInfer 框架对大规模记忆集合进行分批模式挖掘：

```
memory_evolution_committee:
    session = agentos_ts_inference_create(
        query = "分析近期记忆中的新模式和异常",
        max_slices = 10,
        total_token_budget = 100000
    )
    // 分时分析... → 输出 L4 模式发现报告
```

---

## 9. 性能考量

### 9.1 时间复杂度

| 操作 | 复杂度 | 说明 |
|------|--------|------|
| 会话创建 | $O(N \log N)$ | 构建优先队列（N = 候选记忆数） |
| 获取下一时间片 | $O(M \log N)$ | M = 时间片内记忆数 |
| 状态提交 | $O(D)$ | D = 嵌入维度，主要由 EMBED() 决定 |
| 权重更新 | $O(N)$ | 重新计算所有优先级 |

### 9.2 空间复杂度

| 结构 | 空间 |
|------|------|
| 优先队列 | $O(N)$ — 存储所有候选记忆的优先级条目 |
| 推理状态 | $O(D + K)$ — 嵌入向量 + 文本结论 |
| 会话总计 | $O(N + D + K)$ |

### 9.3 延迟预算

建议时间片延迟预算分配：

```
总延迟预算: 10s（用户可感知的推理延迟上限）
  ├─ 检索候选:   0.5s  (L2 FAISS 向量检索)
  ├─ 优先级排序: 0.1s  (堆构建)
  ├─ 时间片1:    3.0s  (LLM推理 + 记忆解码)
  ├─ 时间片2:    3.0s
  ├─ 时间片3:    2.0s
  └─ 结果汇总:   1.4s
```

---

## 10. 安全保障

### 10.1 防止无限循环

- `max_slices` 硬上限（默认 10）
- `total_token_budget` 硬上限
- `timeout_ns` 超时保护
- 队列为空时自动终止

### 10.2 防止优先级退化

当某记忆多次被选中又因 token 不足被放回时，其优先级不变（出队不降权）。但如果触发回溯（第6.3节），则该记忆被惩罚降权。

### 10.3 内存安全

- 所有动态分配的字符串使用 `AGENTOS_MALLOC` / `AGENTOS_FREE`
- 会话销毁时递归释放状态链上的所有 `prev_state`
- `out_slice` 指针在会话内管理，调用者不持有所有权

---

## 11. 配置参数汇总

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `DEFAULT_MAX_SLICES` | 10 | 最大时间片数 |
| `DEFAULT_TOKEN_BUDGET` | 32768 | 总 token 预算 |
| `DEFAULT_TOKENS_PER_SLICE` | 4096 | 每时间片 token 预算 |
| `CHARS_PER_TOKEN` | 3 | token 估算参数 |
| `CONFIDENCE_SATURATION` | 0.95 | 置信度饱和阈值 |
| `CONFIDENCE_STALL` | 0.02 | 置信度停滞阈值 |
| `BACKTRACK_THRESHOLD` | 0.15 | 回溯触发阈值 |
| `PENALTY_FACTOR` | 0.5 | 回溯惩罚因子 |
| `DEFAULT_W_RELEVANCE` | 0.25 | 语义相关性默认权重 |
| `DEFAULT_W_RECENCY` | 0.25 | 时间新鲜度默认权重 |
| `DEFAULT_W_IMPORTANCE` | 0.25 | 重要性默认权重 |
| `DEFAULT_W_STRUCTURE` | 0.25 | 结构关联度默认权重 |

---

## 12. 路线图

| 版本 | 里程碑 | 内容 |
|------|--------|------|
| v0.1.0 | 静态分片 | 固定 token 预算的时间片调度 + 优先级队列 + 状态传递 |
| v0.1.5 | 动态自适应 | 基于置信度变化的动态预算调整 |
| v0.2.0 | 回溯与重规划 | 回溯机制 + 优先级惩罚 + 重规划能力 |
| v0.3.0 | 并行分片 | 多时间片并行推理 + 结果合并 |

---

## 参考文献

1. Hopfield, J. J. (1982). Neural networks and physical systems with emergent collective computational abilities. *PNAS*, 79(8), 2554-2558.
2. Ebbinghaus, H. (1885). *Memory: A Contribution to Experimental Psychology*.
3. Vaswani, A., et al. (2017). Attention is all you need. *NeurIPS 2017*.
4. Dao, T., et al. (2022). FlashAttention: Fast and memory-efficient exact attention. *NeurIPS 2022*.
5. 记忆卷载系统架构详解. MemoryRovol Docs V2.0, 2026-04-27.

Copyright (c) 2025-2026 SPHARX Ltd. All Rights Reserved.
"From data intelligence emerges."

# MemoryRovol 检索重排序算法设计

**版本**: v1.0.0
**日期**: 2026-06-10
**状态**: 设计定稿（与 src/retrieval/rerank.c 实现一致）
**路径**: OpenAirymax/MemoryRovol/docs/design/retrieval_rerank_design.md

## 1. 问题陈述

### 1.1 为什么需要重排序

MemoryRovol 的检索流程中，FAISS 向量索引返回的是基于单一度量（余弦相似度或 L2 距离）的候选排序。在以下场景下，这个排序可能不够精确：

1. **多路召回融合**: 同时使用向量检索、BM25 关键词检索、图检索等多条路径，各自返回排序列表，需要合并为一个统一排序
2. **语义精细匹配**: FAISS 的近似最近邻（ANN）返回的 Top-K 可能包含近似但不精确的结果，需要用更强的模型重新评估
3. **降级容错**: 当 LLM 服务不可用时（网络故障、配额耗尽），系统需要自动降级到本地重排序

### 1.2 重排序的两条路径

```
原始检索结果 (FAISS/BM25/Graph)
    │
    ├─ 路径A: LLM 交叉编码器重排序 (高质量，外部依赖)
    │     └─ agentrt_reranker_rerank()
    │
    └─ 路径B: 基于分数的本地排序 (无外部依赖)
          └─ qsort 降序排列
```

---

## 2. 交叉编码器重排序

### 2.1 数学模型

交叉编码器（Cross-Encoder）将查询和文档拼接后输入 Transformer 模型，直接输出相关性分数。与双编码器（Bi-Encoder，如 FAISS 使用的嵌入模型）相比：

| 特性 | 双编码器 (FAISS) | 交叉编码器 (LLM) |
|------|-----------------|-----------------|
| 编码方式 | query 和 doc 独立编码 | query 和 doc 联合编码 |
| 交互 | 仅通过点积/余弦 | 全注意力交互 |
| 精度 | 较低（但可大规模索引） | 较高（但不可预计算） |
| 延迟 | < 10ms | 100ms–1s |

MemoryRovol 采用两阶段策略：双编码器粗筛 → 交叉编码器精排。

### 2.2 实现

#### 流程

```
agentrt_reranker_rerank(reranker, results, count, query)
    │
    ├─ 1. 取 Top-10 用 LLM 重排序
    │     llm_count = min(count, 10)
    │
    ├─ 2. 对每个候选项构造 prompt:
    │     "Rate the relevance... Query: {query} Document ID: {id}
    │      Respond with ONLY a single number between 0 and 1"
    │
    ├─ 3. LLM 返回 relevance ∈ [0, 1]
    │
    ├─ 4. 混合原始分数和 LLM 分数:
    │     results[i].score = results[i].score * 0.4 + relevance * 0.6
    │
    └─ 5. 全局 qsort 降序排列
```

#### 分数混合公式

$$
\text{score}_{final} = 0.4 \cdot \text{score}_{original} + 0.6 \cdot \text{score}_{llm}
$$

#### 为什么是 0.4:0.6

- **LLM 权重更高（0.6）**: 交叉编码器的语义理解能力远强于向量相似度，应占主导
- **保留原始分数（0.4）**: 防止 LLM 输出不稳定（如幻觉、格式错误）导致排序完全错误
- **0.6 + 0.4 = 1.0**: 保持最终分数仍在合理范围

#### Prompt 设计

```
Rate the relevance of this document to the query on a scale of 0 to 1.
Query: {query}
Document ID: {id}
Respond with ONLY a single number between 0 and 1, nothing else.
```

设计考量：
- "ONLY a single number" — 防止 LLM 输出解释性文字
- "between 0 and 1" — 约束分数范围
- 使用 Document ID 而非全文 — 减少 token 消耗和延迟

#### LLM 不可用时的降级

当 `reranker->use_llm = 0` 或 LLM 调用失败时，跳过重排序，仅执行 qsort 原始排序。降级是静默的，确保检索功能始终可用。

---

## 3. RRF（倒数秩融合）

### 3.1 问题背景

当多条检索路径（向量 + BM25 + 图）各自返回排序列表时，需要将它们合并为一个统一的排序。各路径的分数尺度不同（余弦 0-1、BM25 正实数、图遍历深度），无法直接比较。

### 3.2 数学定义

RRF 不依赖原始分数，仅使用每条结果在其来源列表中的排名：

$$
\text{RRF}(d) = \sum_{l \in L} \frac{1}{k + \text{rank}_l(d) + 1}
$$

其中：
- $L$ 是所有检索路径的集合
- $\text{rank}_l(d)$ 是文档 $d$ 在路径 $l$ 中的排名（从 0 开始）
- $k = 60$（默认，控制排名差异的影响程度）

#### 为什么选择 RRF

| 方法 | 优点 | 缺点 |
|------|------|------|
| RRF | 无需分数归一化，对排名差异不敏感 | 丢失原始分数信息 |
| CombSUM | 保留分数强度信息 | 需要跨系统分数归一化 |
| CombMNZ | 奖励多路召回命中的文档 | 同上，且需要分数校准 |

RRF 是信息检索界的标准融合方法，在 TREC 等评测中表现稳定。

#### k 值选择

$k = 60$（默认，来自 Cormack et al., SIGIR 2009）：

- $k$ 越大，排名差异的影响越小（各排名贡献趋于均匀）
- $k$ 越小，高排名结果的权重越大
- $k=60$ 是经验最优值，在多种检索任务上验证过

#### 数值示例

文档 A 在向量检索排第 1、BM25 排第 3、图检索排第 2：

| 路径 | 排名 r | 贡献 = 1/(60+r+1) |
|------|--------|-------------------|
| 向量 | 0 | 1/61 = 0.01639 |
| BM25 | 2 | 1/63 = 0.01587 |
| 图 | 1 | 1/62 = 0.01613 |
| **RRF 总分** | | **0.04839** |

### 3.3 实现细节

#### FNV-1a 哈希表去重

由于同一条文档可能出现在多个检索路径中，需要按 document ID 去重并累加 RRF 分数。

使用 FNV-1a 哈希（64位） + 开放寻址：

```c
// FNV-1a hash
static size_t rrf_hash_str(const char *s)
{
    size_t h = 14695981039346656037ULL;  // FNV offset basis
    while (*s)
    {
        h ^= (unsigned char)*s;
        h *= 1099511628211ULL;           // FNV prime
        s++;
    }
    return h;
}
```

- 哈希表大小为 2 的幂，负载因子 0.5
- 冲突通过线性探测解决
- 时间复杂度 O(n) 平均（n = 所有候选总数）

#### 处理流程

```
agentrt_reranker_rrf(result_lists, list_counts, num_lists, k, ...)
    │
    ├─ 1. 分配条目数组 + FNV-1a 哈希表
    │
    ├─ 2. 遍历所有列表的所有结果:
    │     对每条结果:
    │       - 哈希查找 → 已存在则累加 RRF 分数
    │                    → 不存在则创建新条目
    │
    ├─ 3. qsort 按 RRF 分数降序排列
    │
    └─ 4. 构造输出数组，释放哈希表
```

#### 优化亮点

- **O5: FNV-1a 哈希表去重**: 替代原先的线性扫描去重（O(n²) → O(n)）
- **S19: qsort 替代冒泡排序**: 避免 O(n²) 排序开销

---

## 4. 在项目中的运行机制

### 4.1 完整检索流程

```
用户查询 "上周讨论的项目架构"
    │
    ├─ 路径1: FAISS 向量检索 → Top-100 候选 (cosine 分数)
    ├─ 路径2: BM25 关键词检索 → Top-50 候选 (BM25 分数)
    ├─ 路径3: L3 图遍历 → Top-30 候选 (路径深度分数)
    │
    ├─ RRF 融合: agentrt_reranker_rrf()
    │     └─ 合并去重 → Top-50 统一排序
    │
    ├─ 交叉编码器重排序: agentrt_reranker_rerank()
    │     └─ Top-10 用 LLM 精排
    │
    └─ 返回 Top-K 结果
```

### 4.2 降级策略

```
try:
    LLM 交叉编码器重排序
except (网络错误, 配额耗尽, 超时):
    自动降级为分数排序
    use_llm = 0（后续请求跳过 LLM）
```

---

## 5. 性能分析

| 操作 | 时间复杂度 | 瓶颈 |
|------|-----------|------|
| 交叉编码器重排 | O(k) + k × LLM延迟 | LLM 网络调用 (~200ms × 10) |
| RRF 融合 | O(N) N=总候选数 | 哈希表操作 |
| 本地排序 | O(N log N) | qsort |

对于典型场景（3 路召回，每路 50 条候选）：
- RRF 融合: ~0.1ms（150 次哈希操作）
- 本地排序: ~0.01ms（150 log 150）
- LLM 重排: ~2s（10 次 LLM 调用）

---

## 6. 参考文献

1. Cormack, G. V., Clarke, C. L. A., & Buettcher, S. (2009). Reciprocal rank fusion outperforms Condorcet and individual rank learning methods. *SIGIR 2009*. — RRF 原始论文
2. Nogueira, R., & Cho, K. (2019). Passage re-ranking with BERT. *arXiv:1901.04085*. — 交叉编码器在检索重排序中的应用
3. Humeau, S., Shuster, K., Lachaux, M. A., & Weston, J. (2020). Poly-encoders: Transformer architectures and pre-training strategies for fast and accurate multi-sentence scoring. *ICLR 2020*. — 编码器架构对比
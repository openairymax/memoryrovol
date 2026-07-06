Copyright (c) 2025-2026 SPHARX Ltd. All Rights Reserved.
"From data intelligence emerges."

# MemoryRovol 相似度度量算法设计

**版本**: v1.1.0
**日期**: 2026-06-15
**状态**: 设计定稿（含数值精度强化）
**路径**: OpenAirymax/MemoryRovol/docs/design/similarity_metrics_design.md

## 1. 问题陈述

### 1.1 相似度计算在 MemoryRovol 中的角色

MemoryRovol 使用 FAISS 向量索引进行语义检索。FAISS 返回的是原始距离度量值（余弦距离、L2 距离、内积），但在不同场景下需要将这些距离转换为可比较的"相似度分数"：

1. **检索排序**: 将 FAISS 返回的距离转换为 [0, 1] 或更高=更好的分数，用于结果排序
2. **向量归一化**: 在存储嵌入向量前进行 L2 归一化，确保余弦相似度和内积的一致性
3. **跨度量比较**: 当系统混合使用多种索引类型时，需要一个统一的分数映射

### 1.2 核心设计目标

- 所有分数映射必须单调（距离越小 → 分数越高）
- 输出范围统一为可比较的区间
- 计算高效（O(dim)，无内存分配）

---

## 2. 算法详解

### 2.1 余弦相似度

#### 数学定义

$$
\text{cosine}(a, b) = \frac{a \cdot b}{\|a\|_2 \cdot \|b\|_2} = \frac{\sum_{i=1}^{n} a_i b_i}{\sqrt{\sum a_i^2} \cdot \sqrt{\sum b_i^2}}
$$

#### 实现（src/layer2_feature/similarity.c:11-23）

```c
float agentrt_similarity_cosine(const float *a, const float *b, size_t dim)
{
    float dot = 0.0f, na = 0.0f, nb = 0.0f;
    for (size_t i = 0; i < dim; i++)
    {
        dot += a[i] * b[i];
        na += a[i] * a[i];
        nb += b[i] * b[i];
    }
    if (na == 0.0f || nb == 0.0f)
        return 0.0f;  // 零向量防护
    return dot / (sqrtf(na) * sqrtf(nb));
}
```

#### 设计要点

1. **单次遍历**: 在一个循环中同时计算点积和两个向量的 L2 范数平方，避免二次遍历
2. **零向量防护**: 若任一向量的范数为零，返回 0.0（而非 NaN），确保调用方不会因除零而崩溃
3. **值域**: 输出 ∈ [-1, 1]，其中 1 表示完全同向，0 表示正交，-1 表示完全反向

#### 为什么选择余弦相似度

对于文本嵌入向量（如 sentence-transformers 生成的 384 维向量），余弦相似度是业界标准，原因：

- **方向敏感而非模长敏感**: 语义相似性体现在向量方向上，而非向量长度。两个表达相同含义的句子可能因文本长度不同而产生不同模长的嵌入，但它们的余弦相似度仍然接近 1
- **归一化后等价于内积**: 当向量已 L2 归一化时，$\cos(a,b) = a \cdot b$，计算可退化为更高效的内积

---

### 2.2 L2 平方距离

#### 数学定义

$$
d_{L2}^2(a, b) = \sum_{i=1}^{n} (a_i - b_i)^2
$$

#### 实现（src/layer2_feature/similarity.c:25-34）

```c
float agentrt_similarity_l2_squared(const float *a, const float *b, size_t dim)
{
    float dist = 0.0f;
    for (size_t i = 0; i < dim; i++)
    {
        float d = a[i] - b[i];
        dist += d * d;
    }
    return dist;
}
```

#### 设计要点

1. **返回平方距离而非距离**: 避免 `sqrt` 操作，因为排序比较时平方距离与距离的单调性相同，不需要开方
2. **值域**: 输出 ∈ [0, +∞)，0 表示完全相同的向量

#### 为什么保留 L2 距离

L2 距离在某些场景下比余弦相似度更敏感：

- **模长差异有意义时**: 例如，长文档的嵌入向量模长通常更大（包含更多语义信息），L2 距离会同时考虑方向和模长差异
- **FAISS IndexFlatL2 兼容性**: FAISS 的暴力搜索 L2 索引直接使用平方 L2 距离，无需转换

---

### 2.3 距离到分数的映射

#### 数学定义

$$
\text{score}(d, \text{metric}) = \begin{cases}
1 - d & \text{if metric = "cosine"} \\
e^{-d} & \text{if metric = "l2"} \\
d & \text{if metric = "ip"}
\end{cases}
$$

#### 实现（src/layer2_feature/similarity.c:36-51）

```c
float agentrt_distance_to_score(float distance, const char *metric)
{
    if (strcmp(metric, "cosine") == 0)
        return 1.0f - distance;      // d ∈ [0,2] → score ∈ [-1,1]
    else if (strcmp(metric, "l2") == 0)
        return expf(-distance);       // d ∈ [0,∞) → score ∈ (0,1]
    else if (strcmp(metric, "ip") == 0)
        return distance;              // 内积本身越高越好
    return 0.0f;
}
```

#### 各映射的数学依据

| 度量类型 | 距离范围 | 映射函数 | 分数范围 | 选择原因 |
|---------|---------|---------|---------|---------|
| cosine | [0, 2] | 1 - d | [-1, 1] | d=0(完全相同)→1.0, d=1(正交)→0.0, d=2(完全相反)→-1.0 |
| l2 | [0, ∞) | e^{-d} | (0, 1] | 高斯核映射，d=0→1.0，大距离→趋近于0，平滑且单调 |
| ip | (-∞, ∞) | d (直通) | (-∞, ∞) | 内积本身越高=越相似，无需转换 |

#### 为什么 L2 使用指数映射 $e^{-d}$

高斯核 $K(a,b) = e^{-\gamma \|a-b\|^2}$ 是 RBF（径向基函数）核的基础，具有以下优良性质：

1. **自动有界**: 无论 L2 距离多大，输出始终 ∈ (0, 1]
2. **平滑衰减**: 距离从 0→1 时，分数从 1→0.368（陡峭但连续），之后缓慢趋近于 0
3. **Mercer 条件**: 指数核满足 Mercer 定理，可解释为再生核希尔伯特空间（RKHS）中的内积
4. **与 softmax 兼容**: 在检索结果重排序时，指数映射后的分数可直接输入 softmax

---

### 2.4 L2 向量归一化

#### 数学定义

$$
\vec{v}_{norm} = \frac{\vec{v}}{\|\vec{v}\|_2} = \frac{\vec{v}}{\sqrt{\sum v_i^2}}
$$

#### 实现（src/layer2_feature/similarity.c:53-68）

```c
void agentrt_similarity_normalize(float *vec, size_t dim)
{
    float norm = 0.0f;
    for (size_t i = 0; i < dim; i++)
        norm += vec[i] * vec[i];

    if (norm > 0.0f)
    {
        float inv = 1.0f / sqrtf(norm);  // 计算倒数，用乘法替代除法
        for (size_t i = 0; i < dim; i++)
            vec[i] *= inv;
    }
}
```

#### 设计要点

1. **原地修改**: 直接在输入数组上操作，避免内存分配
2. **倒数优化**: 预计算 `1/sqrt(norm)`，用乘法替代逐元素的除法（乘法比除法快约 3-5 倍）
3. **零向量防护**: `norm == 0` 时不做任何操作，避免除零

#### 归一化后的数学性质

当所有向量都经过 L2 归一化后：
- $\|v\|_2 = 1$（单位向量，位于单位球面上）
- $\cos(a, b) = a \cdot b$（余弦相似度退化为内积）
- $d_{L2}^2(a, b) = 2 - 2 \cdot \cos(a, b)$（L2 距离和余弦相似度一一对应）

这一性质使得 FAISS IndexFlatIP 和 IndexFlatL2 在归一化向量上产生等效的排序结果。

---

## 3. 在项目中的运行机制

### 3.1 调用链路

```
检索请求
    │
    ├─ FAISS 搜索 → 返回 (record_id, distance) 列表
    │
    ├─ agentrt_distance_to_score(distance, metric)
    │     ├─ cosine → 1 - distance
    │     ├─ l2     → exp(-distance)
    │     └─ ip     → distance (直通)
    │
    └─ 按 score 降序排列 → 返回给调用方
```

### 3.2 与 FAISS 的集成

| FAISS 索引类型 | 返回值 | metric 参数 | score 映射 |
|---------------|--------|------------|-----------|
| IndexFlatIP | 内积 (越高越好) | "ip" | 直通 (distance 即 score) |
| IndexFlatL2 | 平方 L2 距离 | "l2" | exp(-distance) |
| IndexHNSW | 取决于 metric_type | 对应参数 | 相应映射 |

### 3.3 向量写入前的归一化

```
新记忆写入
    │
    ├─ 嵌入模型生成 raw_embedding (384维 float 数组)
    │
    ├─ agentrt_similarity_normalize(raw_embedding, 384)
    │     └─ 原地 L2 归一化
    │
    └─ FAISS.add(normalized_embedding)
```

---

## 4. 数值稳定性分析

### 4.1 v1.1.0 强化: double 精度累加器

**问题**：384 维 float32 向量的点积累加中，每个乘法贡献约 `10^-6 ~ 10^0`，累加 384 次后，float32（尾数 23 位）的机器精度 `ε ≈ 1.2e-7` 乘以 384 ≈ `4.6e-5` 的相对误差可能导致相似度计算结果出现约 `10^-4` 量级的偏差，在高精度检索场景下不可忽视。

**强化方案**：将累加器从 float 升级为 double（尾数 52 位），累加 384 次后 `ε ≈ 2.2e-16 × 384 ≈ 8.4e-14`，精度提升约 9 个数量级。仅最终结果转换回 float。

```c
/* 使用 double 累加器避免 384 维 float 累加的精度损失 */
double dot = 0.0, na = 0.0, nb = 0.0;
for (size_t i = 0; i < dim; i++)
{
    dot += (double)a[i] * (double)b[i];
    na  += (double)a[i] * (double)a[i];
    nb  += (double)b[i] * (double)b[i];
}
return (float)(dot / (sqrt(na) * sqrt(nb)));
```

同样的修改应用于 `normalize()` 函数的范数累加器。

### 4.2 余弦相似度的浮点精度

对于 384 维 float32 向量：
- 点积累加误差: $\epsilon_{dot} \approx 384 \times \epsilon_{machine} \approx 4.6 \times 10^{-5}$（最坏情况）
- 范数计算误差: 同理
- 总体误差: 对于归一化向量，相对误差约 $10^{-4}$ 量级，足够区分语义差异

### 4.3 L2 距离的数值问题

- 当两个向量非常接近时，$a_i - b_i$ 可能发生灾难性抵消（catastrophic cancellation）
- 缓解措施: 使用 float（32位）而非 double 是出于内存和缓存效率的权衡，精度损失在可接受范围内

### 4.4 指数映射的溢出防护

- $e^{-d}$ 当 $d \to \infty$ 时趋近于 0，不会溢出
- 当 $d$ 很大时（如 > 100），`expf(-100) ≈ 3.7e-44`，float 可以表示（最小正规数约 1.2e-38，次正规数可达 1.4e-45）

---

## 5. 性能分析

| 操作 | 时间复杂度 | 内存 | 384维 float 耗时（估算） |
|------|-----------|------|------------------------|
| cosine | O(dim) | O(1) | ~1.5 μs |
| l2_squared | O(dim) | O(1) | ~1.0 μs |
| distance_to_score | O(1) | O(1) | ~0.1 μs |
| normalize | O(dim) | O(1) | ~1.2 μs |

所有操作均为纯数学运算，无内存分配，适合在检索热路径上调用。

---

## 6. 边界情况处理

| 输入条件 | cosine | l2_squared | normalize | distance_to_score |
|---------|--------|-----------|-----------|------------------|
| 零向量 | 返回 0.0 | 正常计算 | 无操作 | 正常 |
| 相同向量 | 返回 1.0 | 返回 0.0 | 不变 | cosine→1.0, l2→1.0 |
| NULL 指针 | 未检查（调用方责任） | 未检查 | 未检查 | 未检查 |

---

## 7. 参考文献

1. Manning, C. D., Raghavan, P., & Schütze, H. (2008). *Introduction to Information Retrieval*. Cambridge University Press. — 第六章：向量空间模型与余弦相似度
2. Johnson, J., Douze, M., & Jégou, H. (2019). Billion-scale similarity search with GPUs. *IEEE Transactions on Big Data*. — FAISS 距离度量设计
3. Schölkopf, B., & Smola, A. J. (2002). *Learning with Kernels*. MIT Press. — RBF 核的数学性质
4. Higham, N. J. (2002). *Accuracy and Stability of Numerical Algorithms* (2nd ed.). SIAM. — 浮点误差分析
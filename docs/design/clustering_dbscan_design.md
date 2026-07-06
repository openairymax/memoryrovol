Copyright (c) 2025-2026 SPHARX Ltd. All Rights Reserved.
"From data intelligence emerges."

# MemoryRovol DBSCAN 聚类算法设计

**版本**: v1.1.0
**日期**: 2026-06-15
**状态**: 设计定稿（含 qsort 排序优化 + 能量保护归一化）
**路径**: OpenAirymax/MemoryRovol/docs/design/clustering_dbscan_design.md

## 1. 问题陈述

### 1.1 聚类在 MemoryRovol 中的角色

MemoryRovol 的 L4 模式层负责从语义向量空间中自动发现记忆的模式和主题。聚类是这一层的核心算法：

1. **主题发现**: 将语义相似（余弦距离近）的记忆聚集成簇，每个簇代表一个"话题"或"概念"
2. **记忆组织**: 为用户呈现结构化的记忆地图，而非扁平列表
3. **冗余检测**: 高度重叠的簇提示可能存在重复记忆
4. **演化追踪**: 随时间对比聚类结果，观察用户兴趣和知识结构的变化

### 1.2 为什么选择 DBSCAN

| 需求 | DBSCAN 特性 | 满足情况 |
|------|-----------|---------|
| 簇数量未知 | 自动发现，无需预设 K | ✓ |
| 任意形状簇 | 基于密度连通，不限球状 | ✓ |
| 噪声容错 | 自动标记离群点为噪声 | ✓ |
| 增量兼容 | 可以在线增量更新 | 部分支持 |
| 参数可解释 | epsilon（邻域半径）+ min_pts（最小点数） | ✓ |

相比之下：
- K-Means 需要预设 K，且限于球状簇
- 层次聚类 O(n³) 复杂度，不适合大规模向量
- HDBSCAN（推荐）在不支持时回退到本实现

---

## 2. 自适应 Epsilon 估计（核心创新）

### 2.1 问题背景

传统 DBSCAN 的最大痛点是 epsilon 参数难以调优。用户通常不知道"合理的邻域半径"应该是多少。MemoryRovol 实现了基于 k-distance 图的自动 epsilon 估计，无需人工调参。

### 2.2 数学原理（Ester et al., KDD 1996）

#### 定义

设 $kdist(i)$ 为点 $i$ 到其第 $(min\_pts-1)$ 近邻的距离。将 $kdist$ 值按降序排列：

$$
f(j) = kdist_{(j)}, \quad j = 1, 2, \ldots, n
$$

其中 $f(1) \geq f(2) \geq \cdots \geq f(n)$。

#### 肘部检测

epsilon 应选择在 k-distance 图的"肘部"拐点：

$$
j^* = \arg\max_j \frac{|\Delta^2 f(j)|}{1 + \overline{|\Delta^1 f(j)|}}
$$

其中：
- 一阶差分: $\Delta^1 f(j)_{prev} = f(j-1) - f(j)$（左侧），$\Delta^1 f(j)_{next} = f(j) - f(j+1)$（右侧）
- 二阶差分: $\Delta^2 f(j) = \Delta^1 f(j)_{next} - \Delta^1 f(j)_{prev}$
- 归一化项: $\overline{|\Delta^1 f(j)|} = \frac{|\Delta^1_{prev}| + |\Delta^1_{next}|}{2}$

#### 直观解释

k-distance 图从高到低的形态：
```
kdist
 │
 │  ╲              ← 远处稀疏点，大距离
 │   ╲
 │    ╲___          ← 肘部（拐点）← epsilon 选这里
 │        ╲___
 │            ╲____ ← 近处密集点，小距离
 │                 ╲___
 └─────────────────────→ 排序索引
```

- **拐点左侧**: 稀疏区域，点间距大，一阶差分大
- **拐点右侧**: 密集区域，点间距小，一阶差分小
- **拐点处**: 二阶差分（曲率）最大化——斜率发生最剧烈变化的地方

分母中的 $1 + \overline{|\Delta^1|}$ 防止渐变区域（虽然一阶差小但非真正拐点）被错误选中。

#### 实现（src/layer4_pattern/clustering.c:171-259）

```c
/* 对每个点计算到第 (min_pts-1) 近邻的距离 */
int kth = min_pts - 1;
if (kth < 1) kth = 1;

for (size_t i = 0; i < count; i++)
{
    const float *pi = vectors + i * dim;
    double *dists_i = (double *) AGENTRT_MALLOC(count * sizeof(double));
    size_t di = 0;

    // 计算到所有其他点的距离
    for (size_t j = 0; j < count; j++)
    {
        if (i == j) continue;
        const float *pj = vectors + j * dim;
        double dsq = 0.0;
        for (int d = 0; d < dim; d++)
        {
            double diff = (double)pi[d] - (double)pj[d];
            dsq += diff * diff;
        }
        dists_i[di++] = sqrt(dsq);
    }

    // 选择排序获取第 kth 个最小值
    for (int kk = 0; kk < kth && kk < (int)di; kk++)
    {
        size_t min_pos = (size_t)kk;
        for (size_t jj = (size_t)kk + 1; jj < di; jj++)
            if (dists_i[jj] < dists_i[min_pos])
                min_pos = jj;
        double tmp = dists_i[kk];
        dists_i[kk] = dists_i[min_pos];
        dists_i[min_pos] = tmp;
    }
    kdist[i] = (kth < (int)di) ? dists_i[kth - 1] : dists_i[di - 1];
    AGENTRT_FREE(dists_i);
}

// 降序排列 kdist
// (...冒泡排序...)

// 寻找肘部拐点
double best_score = 0.0;
size_t elbow_pos  = 0;
for (size_t j = 1; j < count - 1; j++)
{
    double d1_prev = kdist[j - 1] - kdist[j];     // 左差分
    double d1_next = kdist[j] - kdist[j + 1];     // 右差分
    double d2      = d1_next - d1_prev;            // 二阶差分

    double d1_norm = (fabs(d1_prev) + fabs(d1_next)) * 0.5;
    double score   = fabs(d2) / (1.0 + d1_norm);

    if (score > best_score)
    {
        best_score = score;
        elbow_pos  = j;
    }
}

// epsilon = 拐点处的 kdist 值
double auto_eps = kdist[elbow_pos];
if (auto_eps > 0.0 && auto_eps < 10.0)
    eps = (float) auto_eps;
```

#### 数值示例

假设 min_pts=5，排序后 kdist = [2.0, 1.8, 1.6, 1.3, 0.9, 0.8, 0.4, 0.3, 0.3, 0.2, 0.1, ...]

| j | kdist(j) | Δ¹_prev | Δ¹_next | Δ² | score |
|---|---------|---------|---------|-----|-------|
| 1 | 1.8 | 0.2 | 0.2 | 0.0 | 0.00 |
| 2 | 1.6 | 0.2 | 0.3 | 0.1 | 0.07 |
| 3 | 1.3 | 0.3 | 0.4 | 0.1 | 0.07 |
| **4** | **0.9** | **0.4** | **0.1** | **-0.3** | **0.21** ← 拐点 |
| 5 | 0.8 | 0.1 | 0.4 | 0.3 | 0.21 |

拐点在 j=4 → epsilon = kdist(4) = 0.9

---

## 3. DBSCAN 核心算法

### 3.1 算法步骤

```
输入: 向量集合 V, epsilon ε, 最小点数 min_pts
输出: 聚类标签 labels[]

Step 1: 邻域预计算（优化: 单次遍历，O(n²) 距离计算）
    对每对 (i, j), i < j:
        if dist(i, j) ≤ ε²:
            将 j 加入 i 的邻居列表
            将 i 加入 j 的邻居列表

Step 2: 核心点判定
    对每个点 i:
        if |邻居(i)| ≥ min_pts:
            标记 i 为核心点

Step 3: 簇扩展（栈模拟递归，避免调用栈溢出）
    cluster_id = 0
    for each 未访问的点 i:
        if 非核心点:
            labels[i] = -1（初始标记为噪声）
            continue
        cluster_id++
        labels[i] = cluster_id
        将 i 的所有邻居入栈
        while 栈非空:
            q = 出栈()
            if q 是核心点:
                for each q 的邻居 r:
                    if r 未分配簇:
                        labels[r] = cluster_id
                        r 入栈

Step 4: 簇质量门禁
    检查每个簇的大小、噪声比例、轮廓系数
```

### 3.2 关键优化

#### O4: 单次遍历邻居计算

传统实现分两次遍历（先计数、再填充），距离被计算两次。优化后使用动态数组（realloc），在一次遍历中完成：

```c
// 单次遍历：计算距离并直接填充邻居
for (size_t i = 0; i < count; i++)
{
    for (size_t j = i + 1; j < count; j++)
    {
        float dist_sq = 0.0f;
        for (int d = 0; d < dim; d++)
        {
            float diff = pi[d] - pj[d];
            dist_sq += diff * diff;
        }
        if (dist_sq <= eps_sq)
        {
            // 同时填充 i→j 和 j→i（对称性利用）
            add_to_neighbors(i, j);
            add_to_neighbors(j, i);
        }
    }
}
```

#### 栈模拟递归

DBSCAN 的簇扩展天然是递归的，但递归可能导致栈溢出。实现使用显式栈：

```c
int *stack = (int *) AGENTRT_MALLOC(count * sizeof(int));
size_t stack_size = 0;

// 种子点入栈
for (size_t n = 0; n < neighbor_cnts[i]; n++)
{
    int q = neighbor_lists[i][n];
    if (labels[q] == -1 || labels[q] == 0)
    {
        labels[q] = cluster_id;
        stack[stack_size++] = q;
    }
}

// 栈展开
while (stack_size > 0)
{
    int q = stack[--stack_size];
    // ... 扩展 q 的邻居
}
```

---

## 4. 聚类质量评估

### 4.1 最小簇大小检查

确保每个簇的大小 ≥ min_pts。过小的簇可能是噪声被错误聚类，发出 WARN 日志。

### 4.2 噪声比例检查

$$
\text{noise\_ratio} = \frac{\text{噪声点数}}{n}
$$

若 noise_ratio > 0.5（超过一半的点是噪声），说明 epsilon 可能设置不当或数据本身缺乏聚类结构。

### 4.3 简化轮廓系数

标准轮廓系数 $s(i) = \frac{b(i) - a(i)}{\max(a(i), b(i))}$，其中 a(i) 是簇内平均距离，b(i) 是最近簇间平均距离。

MemoryRovol 使用简化版：

$$
\text{silhouette} = \frac{\text{avg\_separation} - \text{avg\_cohesion}}{\max(\text{avg\_separation}, \text{avg\_cohesion})}
$$

- cohesion: 各点到其簇中心的平均距离
- separation: 各簇中心之间的平均距离
- 值域: [-1, 1]，> 0.5 表示良好聚类，< 0.2 需要关注

```c
// 计算簇内紧密度
for (size_t i = 0; i < count; i++)
{
    int cid = labels[i];
    if (cid <= 0) continue;
    // 计算到簇中心距离
    float dist_sq = 0.0f;
    for (int d = 0; d < dim; d++)
        dist_sq += (pi[d] - centroid[d])²;
    total_cohesion += sqrtf(dist_sq);
}

// 计算簇间分离度
for (int ca = 0; ca < num_clusters; ca++)
    for (int cb = ca + 1; cb < num_clusters; cb++)
        total_separation += distance(centroid_a, centroid_b);

float silhouette = (avg_sep - avg_coh) / max(avg_sep, avg_coh);
```

---

## 5. 在项目中的运行机制

### 5.1 调用链路

```
L4 模式层演化周期
    │
    ├─ 从 L2 特征层获取所有向量的 FAISS 索引
    │
    ├─ agentrt_clustering_engine_cluster(engine, vectors, count, ...)
    │     │
    │     ├─ [HAVE_HDBSCAN] → 调用 HDBSCAN 库（双精度转换）
    │     │
    │     └─ [fallback] → DBSCAN 实现:
    │           ├─ 自适应 epsilon 估计 (k-distance 肘部)
    │           ├─ 单次遍历邻居预计算
    │           ├─ 栈模拟簇扩展
    │           └─ 聚类质量门禁
    │
    └─ 簇标签 + 质心 → 传给 L4 模式分析模块
```

### 5.2 默认参数

| 参数 | 默认值 | 说明 |
|------|--------|------|
| min_cluster_size | 5 | 最小簇大小（也用作 DBSCAN 的 min_pts） |
| min_samples | 1 | HDBSCAN 最小样本数 |
| max_clusters | 100 | 最大簇数量上限 |
| epsilon | 0.5 | 邻域半径（自动估计前的默认值） |
| dim | 384 | 向量维度 |

---

## 6. 性能分析

### 6.1 v1.1.0 强化：k-distance 排序优化

**问题**：k-distance 图的降序排列使用冒泡排序（O(n²)），对于 n=5000 需要约 12.5M 次比较交换。

**强化方案**：替换为标准库 `qsort`（O(n log n)），n=5000 时仅约 61K 次比较，加速约 200 倍。

### 6.2 算法复杂度

| 操作 | 时间复杂度 | 空间复杂度 | 说明 |
|------|-----------|-----------|------|
| 自适应 epsilon | O(n²·dim) | O(n²) | k-distance 是全对距离计算 |
| 邻居预计算 | O(n²·dim) | O(n·avg_deg) | 单次遍历，比两次遍历少一半 |
| 簇扩展 | O(n·avg_deg) | O(n) | 栈模拟 |

**总体**: O(n²·dim)，主要瓶颈在距离计算。对于 n=10000，dim=384，约需计算 10⁸/2 = 5×10⁷ 对距离。

### 6.3 优化机会（路线图）

1. **近似最近邻**: 使用 FAISS 的 k-NN 搜索替代全对距离，降至 O(n·k·log n)
2. **分块处理**: 将大向量集合分块，各块独立聚类后合并
3. **增量更新**: 仅重新计算新向量与现有簇的关系

---

## 7. 边界情况

| 场景 | 行为 |
|------|------|
| count = 0 | 返回 AGENTRT_EINVAL |
| 所有点都是噪声 | num_clusters=0, labels 全为 -1 |
| 只有一个簇 | silhouette=0（无簇间距离） |
| epsilon 自动估计失败 | 回退到默认 epsilon=0.5 |
| 内存分配失败 | 逐步释放已分配资源，返回 AGENTRT_ENOMEM |
| HAVE_HDBSCAN 已定义 | 优先使用 HDBSCAN，本实现作为 fallback |

---

## 8. 参考文献

1. Ester, M., Kriegel, H. P., Sander, J., & Xu, X. (1996). A density-based algorithm for discovering clusters in large spatial databases with noise. *KDD 1996*. — DBSCAN 原始论文
2. Campello, R. J. G. B., Moulavi, D., & Sander, J. (2013). Density-based clustering based on hierarchical density estimates. *PAKDD 2013*. — HDBSCAN 算法
3. Rousseeuw, P. J. (1987). Silhouettes: A graphical aid to the interpretation and validation of cluster analysis. *Journal of Computational and Applied Mathematics*, 20. — 轮廓系数
4. Schubert, E., Sander, J., Ester, M., Kriegel, H. P., & Xu, X. (2017). DBSCAN revisited, revisited. *ACM TODS*, 42(3). — DBSCAN 现代综述与边界情况分析
Copyright (c) 2025-2026 SPHARX Ltd. All Rights Reserved.
"From data intelligence emerges."

# MemoryRovol 遗忘衰减算法设计

**版本**: v1.0.0
**日期**: 2026-06-10
**状态**: 设计定稿（与 src/forgetting/decay.c 实现一致）
**路径**: OpenAirymax/MemoryRovol/docs/design/forgetting_decay_design.md

## 1. 问题陈述

### 1.1 遗忘机制的必要性

MemoryRovol 作为长期记忆系统，随时间积累会产生大量低价值记忆。如果不主动清理，会导致：

1. **存储膨胀**: 磁盘空间被无用记忆占据
2. **检索退化**: 索引中噪声记忆比例上升，语义检索精度下降
3. **计算浪费**: 演化周期（evolution cycle）处理大量已无价值的记忆

遗忘机制负责评估每条记忆的"当前价值"，当价值低于阈值时将其归档或删除，为高价值新记忆腾出空间。

### 1.2 与 MemorySwap 的分工

| 维度 | Forgetting（遗忘） | MemorySwap（交换） |
|------|-------------------|-------------------|
| 目的 | 永久删除低价值记忆 | 暂时降级不活跃记忆 |
| 可逆性 | 不可逆 | 可逆 |
| 数学基础 | 艾宾浩斯遗忘曲线 | 多分量加权评分 |
| 输出 | 归档/删除决策 | 层级迁移决策 |

---

## 2. 遗忘策略

系统支持三种遗忘策略，通过 `agentrt_forgetting_config_t.strategy` 字段配置：

### 2.1 艾宾浩斯遗忘（AGENTRT_FORGET_EBBINGHAUS）

#### 数学定义

$$
R(t) = e^{-\lambda \cdot \Delta t}, \quad \Delta t = t_{now} - t_{last\_access} \ (\text{秒})
$$

其中 $\lambda = 0.01$（默认值）。

#### 为什么是 $e^{-\lambda t}$

艾宾浩斯在 1885 年通过实验发现人类记忆保持率随时间呈指数衰减。数学上，指数衰减 $e^{-\lambda t}$ 具有以下性质：

1. **恒定的相对衰减率**: $\frac{dR/dt}{R} = -\lambda$，即每个时间单位的遗忘比例恒定
2. **半衰期不变**: $t_{1/2} = \ln(2)/\lambda$，与初始记忆强度无关
3. **无记忆性**: 未来遗忘速率不依赖过去历史——这是马尔可夫性质的体现

#### 参数选择

$\lambda = 0.01$ 的含义：

| 经过时间 | $R(t)$ 值 | 含义 |
|---------|----------|------|
| 1 分钟 | 0.549 | 约 1 分钟后权重减半 |
| 5 分钟 | 0.050 | 5 分钟后仅剩 5% |
| 10 分钟 | 0.002 | 几乎完全遗忘 |

默认 λ 较大（衰减快）是出于安全考虑：系统默认倾向于遗忘，只有被频繁访问的记忆才能保持高权重。生产环境应根据实际访问模式调整。

#### 实现（src/forgetting/decay.c:172-176）

```c
static double ebbinghaus_weight(double lambda, uint64_t last_access, uint64_t now)
{
    double age_sec = (now - last_access) / 1e9;  // 纳秒转秒
    return exp(-lambda * age_sec);
}
```

**时间精度**: 使用纳秒级时间戳（`agentrt_time_monotonic_ns()`），转换到秒后计算。秒级精度足够，因为遗忘是以分钟/小时为单位的宏观过程。

### 2.2 线性遗忘（AGENTRT_FORGET_LINEAR）

#### 数学定义

$$
R(t) = \max(0, \ 1 - \lambda \cdot \Delta t)
$$

#### 实现（src/forgetting/decay.c:334-340）

```c
case AGENTRT_FORGET_LINEAR:
{
    double age_sec = (now - last_access) / 1e9;
    weight         = 1.0 - effective_lambda * age_sec;
    if (weight < 0)
        weight = 0.0;
}
break;
```

#### 何时使用线性遗忘

- **资源受限场景**: 线性衰减计算更简单（乘法 + 减法 vs 指数 exp 调用）
- **可预测性要求**: 权重降到 0 的时间是确定的：$t_{zero} = 1/\lambda$ 秒
- 缺点：衰减速率恒定，不符合人类记忆的心理学规律

### 2.3 基于访问次数的遗忘（AGENTRT_FORGET_ACCESS_BASED）

#### 数学定义

$$
R(n) = \min\left(1.0, \ \frac{n}{n_{min}}\right)
$$

其中 $n$ 是记录的访问次数，$n_{min}$ 是最小访问次数阈值（默认 1）。

#### 实现（src/forgetting/decay.c:181-186）

```c
static double access_weight(uint32_t access_count, uint32_t min_access)
{
    if (min_access == 0)
        return 0.0;
    return (access_count >= min_access) ? 1.0 : (double) access_count / (double) min_access;
}
```

#### 设计意图

- 最简单的遗忘策略：访问次数不达标 = 可遗忘
- 不依赖时间维度，适合"至少被用过 N 次才保留"的场景
- 与时间衰减策略互补：可以在艾宾浩斯衰减后叠加访问次数门禁

---

## 3. 自适应 Lambda 学习

### 3.1 问题背景

固定 λ 值无法适应不同部署环境下的访问模式差异：

- **开发环境**: 频繁测试，记忆访问密集 → λ 应较小（慢遗忘）
- **生产环境**: 大量记忆，访问稀疏 → λ 应较大（快遗忘）
- **季节性模式**: 用户在某段时间访问频繁，其他时间稀疏

### 3.2 数学模型：监督式梯度调整

#### 核心思想

将 λ 视为可学习参数，通过比较预测的遗忘权重与实际访问情况来调整：

$$
\lambda_{new} = \lambda_{old} - \eta \cdot \nabla_\lambda L
$$

其中：
- $\eta$ = 学习率（默认 0.05）
- $L = \frac{1}{N}\sum_i |R_{pred}(i) - R_{actual}(i)|$（平均绝对误差）

#### 梯度推导

艾宾浩斯公式：$R_{pred} = e^{-\lambda \cdot t}$

对 λ 求偏导：$\frac{\partial R_{pred}}{\partial \lambda} = -t \cdot e^{-\lambda t} = -t \cdot R_{pred}$

当 $R_{actual} > R_{pred}$（低估了访问率，即实际访问比预测的频繁）：
- 需要增大 $R_{pred}$ → 需要减小 λ → $\Delta\lambda$ 为负
- $diff = R_{actual} - R_{pred} > 0$
- $\lambda_{new} = \lambda - \eta \cdot diff$（梯度方向修正，见 S29 FIX）

当 $R_{actual} < R_{pred}$（高估了访问率）：
- 需要减小 $R_{pred}$ → 需要增大 λ → $\Delta\lambda$ 为正
- $diff < 0$
- $\lambda_{new} = \lambda - \eta \cdot diff = \lambda + \eta \cdot |diff|$ ✓

#### 实现（src/forgetting/decay.c:235-301）

```c
static float adapt_lambda(agentrt_forgetting_engine_t *engine)
{
    adaptive_state_t *state = ADAPTIVE(engine);

    // 数据不足时不调整（至少需要 ADAPTIVE_SAMPLE_SIZE/2 = 25 个样本）
    if (state->sample_count < ADAPTIVE_SAMPLE_SIZE / 2)
        return engine->manager.lambda;

    // 单次遍历收集统计量
    float total_error = 0.0f, actual_sum = 0.0f, predicted_sum = 0.0f;
    size_t valid_samples = 0;

    for (size_t i = 0; i < state->sample_count; i++)
    {
        adaptive_record_t *record = &state->samples[i];
        float error = fabsf(record->predicted_weight - record->actual_access_rate);
        total_error += error;
        actual_sum    += record->actual_access_rate;
        predicted_sum += record->predicted_weight;
        valid_samples++;
    }

    state->avg_error = total_error / (float) valid_samples;

    float actual_avg    = actual_sum / (float) valid_samples;
    float predicted_avg = predicted_sum / (float) valid_samples;

    // 梯度方向修正 (S29 FIX):
    // actual > predicted → 需要减慢遗忘 → 减小 lambda
    float diff       = actual_avg - predicted_avg;
    float adjustment = diff * state->learning_rate;
    float new_lambda = engine->manager.lambda - adjustment;

    // Lambda 约束在 [0.001, 1.0]
    if (new_lambda < MIN_LAMBDA) new_lambda = MIN_LAMBDA;
    if (new_lambda > MAX_LAMBDA) new_lambda = MAX_LAMBDA;

    // 环形缓冲区记录历史
    state->lambda_history[state->history_index] = new_lambda;
    state->history_index = (state->history_index + 1) % 100;
    state->total_adjustments++;

    return new_lambda;
}
```

### 3.3 学习率选择

$\eta = 0.05$（DEFAULT_LEARNING_RATE）：

- 太小（如 0.001）：收敛过慢，需要数百次调整才能适应环境变化
- 太大（如 0.5）：可能振荡，λ 在 MIN/MAX 之间来回跳变
- 0.05 是一个保守但有效的选择：每次调整 λ 最多变化 0.05×1.0=0.05

### 3.4 环形缓冲区设计

样本缓冲区（`ADAPTIVE_SAMPLE_SIZE = 50`）使用环形覆盖策略：
- 新样本始终覆盖最旧样本
- 保证样本反映最近的访问模式
- 避免旧样本污染当前 λ 估计

Lambda 历史缓冲区（100 个位置）：
- 记录每次 λ 调整的值
- 用于调试和可视化 λ 的演化轨迹
- 环形覆盖避免无限增长

---

## 4. 在项目中的运行机制

### 4.1 权重获取流程

```
agentrt_forgetting_get_weight(engine, record_id, &weight)
    │
    ├─ 1. 从元数据库查询记录 (agentrt_raw_metadata_db_query)
    │     ├─ 获取 last_access (优先) 或 modified_ns / created_ns
    │     └─ 获取 access_count
    │
    ├─ 2. 根据策略计算权重:
    │     ├─ EBBINGHAUS: weight = exp(-λ · age_sec)
    │     ├─ LINEAR:     weight = max(0, 1 - λ · age_sec)
    │     └─ ACCESS:     weight = min(1, access_count / min_access)
    │
    ├─ 3. 若未查到元数据，fallback:
    │     ├─ EBBINGHAUS/LINEAR → weight = 1.0 (新记忆不可遗忘)
    │     └─ ACCESS → weight = access_weight(1, min_access)
    │
    └─ 4. 若自适应启用，记录样本:
          record_adaptive_sample(state, record_id, weight, accessed?)
```

### 4.2 自动裁剪线程

```
auto_worker(engine)
    │
    └─ 循环(每 check_interval_sec 秒):
          │
          └─ agentrt_forgetting_prune(engine, NULL)
                │
                ├─ 遍历所有记录
                ├─ 计算遗忘权重
                ├─ 权重 < threshold → 归档或删除
                └─ 更新统计
```

### 4.3 与元数据的时间字段关系

遗忘算法依赖元数据的 `last_access` 字段（见 S22 FIX）：

```
优先级: last_access > modified_ns > created_ns
```

- `last_access`: 记录最后被检索/读取的时间（最准确的"最近使用"指标）
- `modified_ns`: 元数据最后修改时间（次优选择）
- `created_ns`: 记录创建时间（最后回退）

这个优先级设计确保遗忘基于"实际使用热度"而非"元数据编辑频率"。

---

## 5. Lambda 参数调优指南

### 5.1 λ 值与半衰期对应表

| λ 值 | 半衰期 | 衰减到 5% | 适用场景 |
|------|--------|----------|---------|
| 0.001 | 693 秒 ≈ 11.6 分钟 | 2996 秒 ≈ 50 分钟 | 长期保留（开发/调试） |
| 0.01 | 69.3 秒 ≈ 1.2 分钟 | 300 秒 ≈ 5 分钟 | 默认（平衡） |
| 0.1 | 6.9 秒 | 30 秒 | 激进遗忘（大规模生产） |
| 1.0 | 0.69 秒 | 3 秒 | 即时遗忘（仅保留当前会话） |

### 5.2 阈值选择

`threshold = 0.3`（默认）：
- 权重 < 0.3 的记忆标记为"可遗忘"
- 以 λ=0.01 为例：约 120 秒（2 分钟）无访问即进入可遗忘区间
- 可根据业务需求调整：安全场景用 0.1，性能场景用 0.5

---

## 6. 边界情况处理

| 场景 | 行为 |
|------|------|
| λ = 0（最小值被拦截为 0.001） | MIN_LAMBDA = 0.001 防止永不过期 |
| λ > 1.0 | 被 clamp 到 MAX_LAMBDA = 1.0 |
| 元数据不存在 | EBBINGHAUS/LINEAR 返回 1.0（不遗忘），ACCESS 返回 1/min_access |
| 记录从未被访问 | last_access = 0 → 回退到 modified_ns 或 created_ns |
| min_access = 0（ACCESS 策略） | 直接返回 0.0（任何记录都可遗忘） |
| 自适应样本不足（< 25） | 不调整 λ，返回当前值 |
| 空指针 engine | 返回 AGENTRT_EINVAL |

---

## 7. 性能分析

| 操作 | 时间复杂度 | 瓶颈 |
|------|-----------|------|
| get_weight (有元数据) | O(1) + DB 查询 | SQLite 查询延迟 |
| get_weight (无元数据) | O(1) | 无 |
| adapt_lambda | O(S) S=样本数 | 遍历环形缓冲区 (≤ 50) |
| update_adaptive | O(S) + 锁开销 | 同 adapt_lambda |
| prune（全量） | O(N) N=总记录数 | 元数据查询 × N |

---

## 8. 参考文献

1. Ebbinghaus, H. (1885). *Memory: A Contribution to Experimental Psychology*. — 遗忘曲线理论基础
2. Murre, J. M. J., & Dros, J. (2015). Replication and analysis of Ebbinghaus' forgetting curve. *PLOS ONE*, 10(7). — 现代验证
3. Rubin, D. C., & Wenzel, A. E. (1996). One hundred years of forgetting. *Psychological Bulletin*, 120(3). — 遗忘函数综述
4. Wixted, J. T. (2004). The psychology and neuroscience of forgetting. *Annual Review of Psychology*, 55. — 遗忘的神经科学基础
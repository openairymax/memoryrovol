# MemoryRovol 文档中心

**最新**: 2026-06-10
**状态**: 索引页
**路径**: OpenAirymax/MemoryRovol/docs/README.md

本文档中心包含 MemoryRovol 记忆系统的核心技术文档，涵盖架构设计、API 接口、算法设计和理论基础。

---

## 📚 文档目录

### 架构文档 (`architecture/`)
- [memoryrovol.md](architecture/memoryrovol.md) - 已迁移至 [Docs/Capital_Architecture/memoryrovol.md](../../Docs/Capital_Architecture/memoryrovol.md)

### API 文档 (`api/`)
- [memory_syscalls.md](api/memory_syscalls.md) - 已迁移至 [Docs/Capital_API/syscalls/memory.md](../../Docs/Capital_API/syscalls/memory.md)

### 算法设计文档 (`design/`)
- [memory_swap_design.md](design/memory_swap_design.md) - MemorySwap 热/温/冷三层记忆交换算法
- [similarity_metrics_design.md](design/similarity_metrics_design.md) - 相似度度量（余弦/L2/IP/归一化）
- [forgetting_decay_design.md](design/forgetting_decay_design.md) - 遗忘衰减（艾宾浩斯/线性/自适应λ）
- [clustering_dbscan_design.md](design/clustering_dbscan_design.md) - DBSCAN 聚类（自适应ε/肘部检测）
- [retrieval_rerank_design.md](design/retrieval_rerank_design.md) - 检索重排序（RRF融合/交叉编码器）
- [cache_lru_design.md](design/cache_lru_design.md) - LRU 缓存（TTL/EMA统计）
- [time_slicing_design.md](design/time_slicing_design.md) - 时间分片调度算法
- [记忆层理论.md](design/记忆层理论.md) - AgentOS 记忆层理论（CN）
- [memory_theory.md](design/memory_theory.md) - Memory Layer Theory (EN)

---

## 📖 快速导航

| 主题 | 文档链接 |
|------|----------|
| 系统架构 | [architecture/memoryrovol.md](architecture/memoryrovol.md) |
| API 参考 | [api/memory_syscalls.md](api/memory_syscalls.md) |
| MemorySwap 算法 | [design/memory_swap_design.md](design/memory_swap_design.md) |
| 相似度度量 | [design/similarity_metrics_design.md](design/similarity_metrics_design.md) |
| 遗忘衰减 | [design/forgetting_decay_design.md](design/forgetting_decay_design.md) |
| DBSCAN 聚类 | [design/clustering_dbscan_design.md](design/clustering_dbscan_design.md) |
| 检索重排序 | [design/retrieval_rerank_design.md](design/retrieval_rerank_design.md) |
| LRU 缓存 | [design/cache_lru_design.md](design/cache_lru_design.md) |
| 时间分片 | [design/time_slicing_design.md](design/time_slicing_design.md) |
| 理论基础 (CN) | [design/记忆层理论.md](design/记忆层理论.md) |
| Memory Theory (EN) | [design/memory_theory.md](design/memory_theory.md) |

---

## 🗂️ 目录结构

```
docs/
├── README.md                    ← 本文档（根索引）
├── architecture/
│   └── memoryrovol.md           ← 已迁移至 Docs/Capital_Architecture/
├── api/
│   └── memory_syscalls.md       ← 已迁移至 Docs/Capital_API/
└── design/
    ├── memory_swap_design.md    ← MemorySwap 交换算法
    ├── similarity_metrics_design.md ← 相似度度量算法
    ├── forgetting_decay_design.md   ← 遗忘衰减算法
    ├── clustering_dbscan_design.md  ← DBSCAN 聚类算法
    ├── retrieval_rerank_design.md   ← 检索重排序算法
    ├── cache_lru_design.md          ← LRU 缓存算法
    ├── time_slicing_design.md       ← 时间分片算法
    ├── 记忆层理论.md                ← 记忆理论（中文）
    └── memory_theory.md             ← 记忆理论（英文）
```

---

## 🔄 文档更新

本文档随 MemoryRovol 代码同步更新。所有算法设计文档统一存放于 `design/` 子目录，根目录仅保留 README.md 索引文件。

© 2025-2026 SPHARX Ltd. All Rights Reserved.
*"From data intelligence emerges."*

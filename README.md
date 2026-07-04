# MemoryRovol — 独立记忆系统仓库

**MemoryRovol** 是 AgentOS 的**核心记忆引擎**，实现了一个从原始数据到深层模式的四层渐进式记忆架构。

这是一个独立的仓库，提供可插拔的编译后包，用于增强 AgentOS 的记忆能力。

---

## 🎯 设计理念

MemoryRovol 的设计基于以下核心理念：

- **层次化记忆**: 记忆从具体到抽象，从短期到长期，分层次存储和处理
- **渐进式抽象**: 数据在逐层传递中不断抽象和提炼，形成更高层次的知识
- **自演化**: 记忆系统能自主学习，发现模式，持续优化记忆结构
- **多模态**: 支持文本、向量、图结构等多种记忆形式的统一管理

---

## 📦 四层架构

```
                      ┌──────────────────────┐
                      │   Application Layer   │
                      └──────────┬───────────┘
                                 │
                      ┌──────────▼───────────┐
                      │    Retriever (检索)   │
                      │  吸引子网络 / 级联检索  │
                      └──────────┬───────────┘
                                 │
    ┌────────────────────────────┼────────────────────────────┐
    │                            │                            │
    ▼                            ▼                            ▼
┌──────────────────┐  ┌──────────────────┐  ┌──────────────────┐
│   L1: Raw Layer  │  │  L2: Feature     │  │  L3: Structure   │
│   (原始数据层)    │  │  Layer (特征层)   │  │  Layer (结构层)   │
│                  │  │                  │  │                  │
│  FileSystem      │  │  FAISS 向量索引   │  │  图数据库        │
│  SQLite          │  │  语义嵌入         │  │  知识图谱        │
│  原始记录         │  │  相似度搜索       │  │  关系推理        │
└──────┬───────────┘  └──────┬───────────┘  └──────┬───────────┘
       │                     │                     │
       └─────────────────────┼─────────────────────┘
                             │
                             ▼
                    ┌──────────────────┐
                    │  L4: Pattern     │
                    │  Layer (模式层)   │
                    │                  │
                    │  TDA 拓扑分析     │
                    │  HDBSCAN 聚类     │
                    │  深层模式挖掘     │
                    └──────────────────┘
```

### L1: 原始层 (Raw Layer)

最基础的记忆层，存储未经处理的原始数据。

- **存储介质**: 文件系统 + SQLite 数据库
- **数据类型**: 文本记录、日志、交互历史、原始文档
- **操作**: 写入、读取、按时间范围查询
- **特点**: 低成本、高容量、持久化

### L2: 特征层 (Feature Layer)

对原始数据进行向量化处理，构建语义索引。

- **存储引擎**: FAISS 向量索引库
- **嵌入模型**: 支持多种嵌入模型
- **搜索能力**: 基于余弦相似度的语义搜索
- **索引类型**: IVF、HNSW、Flat（根据场景选择）

### L3: 结构层 (Structure Layer)

保存知识的结构化表示，构建实体间的关联关系。

- **存储引擎**: 图数据库
- **数据类型**: 实体、关系、属性构成的知识图谱
- **推理能力**: 基于图结构的路径发现和关系推理
- **应用场景**: 概念关联、因果推断、知识推理

### L4: 模式层 (Pattern Layer)

最高层次的记忆抽象，自动发现和存储数据中的深层模式。

- **分析方法**: 拓扑数据分析 (TDA)
- **聚类算法**: HDBSCAN 层次聚类
- **输出**: 行为模式、趋势规律、异常检测规则
- **演化**: 持续学习，随着数据积累不断更新模式

---

## 🔍 检索机制

MemoryRovol 实现了多种检索策略，可根据场景灵活组合：

### 吸引子网络检索

模拟大脑的吸引子网络机制，通过部分输入重建完整记忆：

```
输入(部分线索) → 特征提取 → 吸引子网络 → 完整记忆输出
```

### 分层级联检索

从 L4 到 L1 逐层搜索，优先返回更高层次的抽象记忆：

```
L4(模式匹配) → L3(结构推理) → L2(语义搜索) → L1(原始查询)
```

### 混合搜索策略

结合多种检索方式，综合评分排序：

```c
results = hybrid_search(
    query="系统架构设计",
    weights={
        "semantic": 0.4,   // L2 语义相似度
        "structural": 0.3, // L3 结构关联
        "recency": 0.2,    // 时间衰减
        "pattern": 0.1     // L4 模式匹配
    }
);
```

---

## 📁 项目结构

```
memoryrovol/
├── include/              # 公共头文件
│   ├── memoryrovol.h     # 主 API
│   ├── layer1_raw.h      # L1 接口
│   ├── layer2_feature.h  # L2 接口
│   ├── layer3_structure.h # L3 接口
│   ├── layer4_pattern.h  # L4 接口
│   ├── retrieval.h       # 检索接口
│   ├── forgetting.h      # 遗忘机制
│   └── config.h          # 配置接口
├── src/                  # 实现代码
│   ├── layer1_raw/       # L1 实现
│   ├── layer2_feature/   # L2 实现
│   ├── layer3_structure/ # L3 实现
│   ├── layer4_pattern/   # L4 实现
│   ├── retrieval/        # 检索实现
│   └── forgetting/       # 遗忘实现
├── tests/                # 测试代码
├── CMakeLists.txt        # 构建配置
└── README.md             # 项目说明
```

---

## 🚀 构建与集成

### 编译

```bash
mkdir build && cd build
cmake ..
cmake --build . --config Release
```

### 集成到 AgentOS

MemoryRovol 作为可插拔模块集成到 AgentOS 中：

1. 编译生成动态库 (`.so`/`.dll`/`.dylib`)
2. 在 AgentOS 配置中指定 MemoryRovol 路径
3. AgentOS 启动时通过 `dlopen`/`LoadLibrary` 加载

```c
// 示例：加载 MemoryRovol
void* handle = dlopen("libmemoryrovol.so", RTLD_NOW);
if (handle) {
    memoryrovol_init_t init = (memoryrovol_init_t)dlsym(handle, "memoryrovol_init");
    if (init) {
        init(&config);
    }
}
```

---

## 📝 许可证

本项目为 **SPHARX Ltd. 独立闭源商业软件**，采用 SPHARX Ltd. 商业 EULA（`LicenseRef-SPHARX-MemoryRovol-EULA-1.0`）治理。MemoryRovol 作为 Airymax 平台的独立商业模块，不纳入 OpenAirymax 主仓库的 AGPL v3 + Apache 2.0 双许可证体系。详见 [LICENSE](LICENSE) 文件。

**授权层级**: Trial（30 天试用）/ Pro（单实例）/ Enterprise（多实例）/ Enterprise+（无限部署+优先支持）

© 2026 SPHARX Ltd. All Rights Reserved.

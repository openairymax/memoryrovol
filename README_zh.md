<div align="center">

# Airymax MemoryRovol

> Airymax AI 智能体运行时平台的商业记忆提供者 ——
> 以闭源、可插拔的 C 库形式实现完整 L1-L4 记忆分层，
> 通过弱符号 bridge API 链接进 AgentRT 运行时。

**语言:** [English](README.md) | 简体中文

Powered by SPHARX · "From data intelligence emerges."

[![Version](https://img.shields.io/badge/version-0.1.1-5a6b7e)](https://atomgit.com/spharx/memoryrovol/releases)
[![License](https://img.shields.io/badge/license-SPHARX%20EULA%20v1.0-cc0000)](LICENSE)
[![Branch](https://img.shields.io/badge/branch-feature%2Fofficial--hubs--01-6f42c1)](https://atomgit.com/spharx/memoryrovol)

[![Language](https://img.shields.io/badge/language-C%202011-00599C?logo=c\&logoColor=white)](https://en.wikipedia.org/wiki/C_(programming_language))
[![Build](https://img.shields.io/badge/build-CMake%203.20+-064F8C?logo=cmake\&logoColor=white)](https://cmake.org)
[![Tier](https://img.shields.io/badge/tier-Trial%20%7C%20Pro%20%7C%20Enterprise%20%7C%20Enterprise%2B-8A2BE2)](LICENSE)

</div>

---

> ⚠️ **闭源商业产品。**
> MemoryRovol **不**适用 Airymax 平台其余部分采用的 AGPL v3 + Apache 2.0 双许可证。
> 它受 **SPHARX 商业 EULA v1.0**（`LicenseRef-SPHARX-MemoryRovol-EULA-1.0`）治理，
> 归属 **`spharx`** 组织（非 `openairymax`）。
> 使用需持有与授权层级绑定的有效 License Key。详见 [许可证](#许可证) 与 [LICENSE](LICENSE) 文件。

---

## 概述

**MemoryRovol** 是 Airymax 的商业记忆提供者。它以预编译、许可证门控的 C 静态库
（`.a` / `.lib`）形式实现 Airymax 四层记忆架构的**完整 L1-L4 分层** ——
L1 原始层、L2 特征层、L3 结构层、L4 模式层 —— 在构建期链接进 AgentRT 运行时。
运行时加载时，CoreLoopThree bridge 通过弱符号契约解析 MemoryRovol ——
若已链接 MemoryRovol，bridge 将记忆调用路由到它；否则 bridge 透明降级到运行时内置的开源提供者
（仅覆盖 L1 与 L2）。

它是 [`products/`](https://atomgit.com/openairymax/products) 管理仓下三个叶子仓之一，
另两个为 `desktop`（个人客户端）和 `docker`（部署镜像）。与另两个不同，它位于
**`spharx`** 组织下，采用商业 EULA 发布。MemoryRovol 是独立的 CMake 构建 C 库
（`agentos-memoryrovol`），具备四层架构、LRU 缓存、内存交换（热/温/冷三层）、遗忘衰减、
检索引擎，以及许可证执行（RSA-4096 离线验证，四级授权模型：Trial / Pro / Enterprise / Enterprise+）。

MemoryRovol 面向需要知识图谱（L3）与拓扑驱动的模式发现（L4）能力、超越开源 L1/L2 基线的
集成商、OEM 与企业客户。闭源二进制以剥离符号、可选 OLLVM 混淆的静态库形式交付；
构建脚本（`scripts/*.sh`）与 `CMakeLists.txt` 本身作为构建工具以 AGPL v3 + Apache 2.0 双许可证分发。

## 目录结构

```
memoryrovol/
├── include/                          # 公共 C 头文件
│   ├── memoryrovol.h                 #   主 API（agentrt_memoryrov_*）
│   ├── layer1_raw.h                  #   L1 接口
│   ├── layer2_feature.h              #   L2 接口
│   ├── layer3_structure.h            #   L3 接口（商业）
│   ├── layer4_pattern.h              #   L4 接口（商业）
│   ├── retrieval.h                   #   检索接口
│   ├── forgetting.h                  #   遗忘机制（艾宾浩斯 / 线性 / 自适应 λ）
│   ├── memory_swap.h                 #   热/温/冷分层交换
│   ├── vector_store.h                #   向量存储抽象
│   ├── llm_client.h                  #   LLM 客户端（嵌入 / 重排序）
│   ├── cross_layer_event.h           #   跨层事件队列
│   ├── license.h                     #   许可证验证（RSA-4096，4 级）
│   ├── logger.h  config.h
│   └── memory_swap_test.h
│
├── src/                              # 实现（闭源二进制）
│   ├── memoryrovol.c                 #   公共 API 与生命周期
│   ├── memoryrovol_bridge_api.c      #   CoreLoopThree bridge 的强符号
│   ├── memoryrovol_provider.c        #   提供者注册
│   ├── memoryrovol_internal.h
│   ├── layer1_raw/                   #   L1 实现
│   │   ├── storage.c  metadata.c  compression.c  serialization.c
│   │   ├── layer1_raw_io.c  async_storage_engine.c  advanced_storage*.c
│   │   └── layer1_raw_queue.c
│   ├── layer2_feature/               #   L2 实现
│   │   ├── embedder.c  similarity.c  index.c  bm25.c  hybrid.c
│   ├── layer3_structure/             #   L3 实现（商业）
│   │   ├── graph.c  relation.c  binder.c  unbinder.c  sequence.c
│   ├── layer4_pattern/               #   L4 实现（商业）
│   │   ├── clustering.c  miner.c  miner_discover.c  validator.c
│   │   ├── persistence.c  persistence_io.c  layer4_pattern.c
│   ├── retrieval/                    #   检索引擎
│   │   ├── retrieval.c  attractor.c  rerank.c  energy.c  cache.c  mount.c
│   ├── forgetting/                   #   遗忘引擎
│   │   ├── decay.c  prune.c  archive.c  revive.c
│   ├── license.c                     #   许可证执行
│   ├── llm_client.c                  #   LLM 客户端
│   ├── memory_swap.c                 #   热/温/冷交换引擎
│   ├── lru_cache.c  memory_pool.c  memory_optimizer.c  memory_swap.c
│   ├── garbage_collector.c  frag_monitor.c  monitoring.c  monitoring_metrics.c
│   ├── vector_store.c  config.c  cross_layer_event_queue.c
│   └── CMakeLists.txt
│
├── tests/                            # 测试套件（BUILD_TESTS=ON 时构建）
│   ├── test_layer1_raw.c             #   L1 单元测试
│   ├── test_layer2_feature.c         #   L2 单元测试
│   ├── test_layer3_structure.c       #   L3 单元测试（门控）
│   ├── test_layer4_pattern.c         #   L4 单元测试（门控）
│   ├── test_retrieval.c  test_forgetting.c  test_memory_swap.c
│   ├── test_license.c  test_license_gating.c
│   ├── test_l1_throughput_bench.c  test_l2_embedding_recall.c
│   ├── test_l3_graph_perf.c  test_l4_clustering_quality.c
│   ├── e2e_l3_l4.c                   #   L3+L4 端到端集成
│   ├── test_full_stack_integration.c
│   └── CMakeLists.txt
│
├── tools/                            # 许可证工具（仅 PRO 构建）
│   ├── license_sign.c                #   RSA-4096 许可证签名器
│   ├── license_signer.c              #   CLI 前端
│   └── CMakeLists.txt
│
├── scripts/                          # 构建流水线脚本
│   ├── precompile.sh                 #   构建预编译商业 .a/.lib
│   ├── test_build_modes.sh           #   验证 OSS / PRO / PRO_LIB 模式
│   └── pipeline/                     #   CI 流水线辅助
│
├── docs/                             # 文档中心
│   ├── README.md                     #   文档索引
│   ├── architecture/                 #   架构文档
│   ├── api/                          #   API 参考
│   └── design/                       #   算法设计文档
│                                     #     （MemorySwap、相似度、遗忘、
│                                     #      DBSCAN、重排序、LRU、时间分片等）
│
├── .github/                          # CI 工作流
├── .clang-format  .editorconfig  .gitattributes  .git-blame-ignore-revs
├── .pre-commit-config.yaml
├── CMakeLists.txt                    # 顶层构建（project agentos-memoryrovol）
├── LICENSE                           # SPHARX 商业 EULA v1.0
├── NOTICE                            # 版权与第三方声明
├── README.md                         # 英文版
└── README_zh.md                      # 本文件
```

## 功能 / 组件

### 记忆分层

Airymax 定义了四层记忆架构。MemoryRovol 提供**完整 L1-L4** 栈；开源运行时仅覆盖 L1/L2 基线。

| 层 | 名称 | 存储 | 许可证 | 提供者 |
|----|------|------|--------|--------|
| **L1** | 原始层 | 文件系统 + SQLite | AGPL v3 + Apache 2.0（开源） | 内置运行时提供者 |
| **L2** | 特征层 | FAISS 向量索引 | AGPL v3 + Apache 2.0（开源） | 内置运行时提供者 |
| **L3** | 结构层 | 知识图谱（实体、关系） | **SPHARX EULA v1.0（商业）** | **MemoryRovol** |
| **L4** | 模式层 | TDA + HDBSCAN 聚类 | **SPHARX EULA v1.0（商业）** | **MemoryRovol** |

```
                    ┌──────────────────────┐
                    │    应用层            │
                    └──────────┬───────────┘
                               │
                    ┌──────────▼───────────┐
                    │   Retriever（检索）  │
                    │   吸引子网络         │
                    │   级联检索           │
                    └──────────┬───────────┘
                               │
   ┌──────────────────────────┼──────────────────────────┐
   │                          │                          │
   ▼                          ▼                          ▼
┌─────────────┐      ┌────────────────┐      ┌──────────────────┐
│ L1：原始层  │      │ L2：特征层     │      │ L3：结构层       │
│（开源）     │      │（开源）        │      │（MemoryRovol）   │
│ 文件系统    │      │ FAISS 向量     │      │ 知识图谱         │
│ SQLite      │      │ 语义嵌入       │      │ 关系推理         │
└─────────────┘      └────────────────┘      └──────────────────┘
                                                       │
                                                       ▼
                                            ┌──────────────────┐
                                            │ L4：模式层       │
                                            │（MemoryRovol）   │
                                            │ TDA、HDBSCAN     │
                                            │ 行为模式         │
                                            └──────────────────┘
```

- **L3 —— 结构层（商业）**：存储结构化知识表示与实体间关系，构成支持路径发现与关系推理的知识图谱。
  支撑概念关联、因果推断与知识级检索。
- **L4 —— 模式层（商业）**：最高抽象层。通过拓扑数据分析（TDA）与 HDBSCAN 层次聚类发现并持久化
  数据中的深层行为与拓扑模式，随数据积累持续自演化。输出行为模式、趋势规律与异常检测器。

### 检索引擎

MemoryRovol 提供多种可组合的检索策略：

- **吸引子网络检索** —— 通过部分线索重建完整记忆，模拟大脑吸引子动力学。
- **分级级联检索** —— 从 L4 → L3 → L2 → L1 逐层搜索，优先返回更高层次的抽象匹配。
- **混合搜索** —— 融合语义（L2）、结构（L3）、时近性与模式（L4）评分，权重可配置。

### 构建模式

| 模式 | CMake 选项 | 构建的层 | 产出 | 用途 |
|------|-----------|----------|------|------|
| **OSS** | `-DMEMORYROVOL_OSS=ON` | 仅 L1 + L2（无 L3/L4/遗忘） | 从源码构建 静态/共享库 | 开源基线；安装头文件排除 L3/L4/遗忘/binder |
| **PRO（从源码）** | _（默认）_ | L1 + L2 + L3 + L4 + 遗忘 | 从源码构建 静态/共享库 | SPHARX 内部构建，有源码访问权的集成商 |
| **PRO_LIB** | `-DMEMORYROVOL_PRO_LIB=/path/to/libmemoryrovol_pro.a` | 链接预编译商业库 | 以 IMPORTED 形式导入 `.a`/`.lib` | 外部客户交付 —— 闭源二进制，含完整 L1-L4 |

OSS 与 PRO_LIB 互斥；同时设置会触发致命 CMake 错误。

### 授权层级（运行时门控）

运行时许可证验证器（`include/license.h`）执行四级授权模型。每个 License Key
经 RSA-4096 签名，通过 `__attribute__((constructor))` 初始化器离线验证：

| 层级 | Level 枚举 | 能力 |
|------|-----------|------|
| **Trial** | `AGENTRT_LICENSE_TRIAL`（0） | 时限评估（30 天），100 条上限，3 秒延迟，仅 L1+L2 |
| **Pro** | `AGENTRT_LICENSE_PRO`（1） | 单实例生产；解锁 L3 |
| **Enterprise** | `AGENTRT_LICENSE_ENTERPRISE`（2） | 多实例部署；解锁 L4 |
| **Enterprise+** | `AGENTRT_LICENSE_ENTERPRISE_PLUS`（3） | 无限部署 + 优先支持；全部功能 |

License ID 绑定客户，不得共享、再分发、再许可或转让。签名工具位于 `tools/`。

### 技术栈与依赖

| 层次 | 技术 |
|------|------|
| 语言 | C 2011（POSIX.1-2008 / XSI 700） |
| 构建 | CMake ≥ 3.20 + Ninja / Make |
| 向量索引 | FAISS（IVF / HNSW / Flat） |
| 存储 | SQLite3（L1 原始层） |
| 序列化 | cJSON、libyaml |
| 网络 | libcurl（LLM 客户端） |
| 加密 | OpenSSL（RSA-4096 许可证签名） |
| 线程 | pthreads |
| 可观测性 | OpenTelemetry tracing（可选，`ENABLE_TRACING=ON`） |
| 嵌入 | Sentence Transformers（可选，`USE_SENTENCE_TRANSFORMERS=ON`） |
| 安全加固 | `-fstack-protector-strong`、`_FORTIFY_SOURCE=2`、`-fPIE`、`-Wl,-z,relro,-z,now`、`-pie`、`-Wformat -Wformat-security`、`-fno-omit-frame-pointer` |
| 合规 | `AGENTRT_COMPLIANCE_STRICT` 投毒禁用函数（force-include） |

## 上游依赖

```
   ┌─────────────────────────────────────────────┐
   │  atoms/memoryrovol/（bridge API，弱符号）   │
   │  AgentRT 运行时内的 CoreLoopThree bridge    │
   └────────────────────┬────────────────────────┘
                        │ 链接期解析弱符号
                        ▼
   ┌─────────────────────────────────────────────┐
   │     products/memoryrovol（本仓）            │
   │   memoryrovol_bridge_api.c  ← 强符号        │
   │   agentrt_memoryrov_*       ← 公共 API      │
   │   L1 原始层 + L2 特征层     ← 开源          │
   │   L3 结构层 + L4 模式层     ← 商业          │
   └────────────────────┬────────────────────────┘
                        │ AGENTRT_WITH_MEMORYROVOL=ON（CMake）
                        ▼
   ┌─────────────────────────────────────────────┐
   │  AgentRT 运行时（sdk/agentrt）              │
   │  → 被 products/docker 镜像打包              │
   │  → 被 products/desktop 客户端消费           │
   └─────────────────────────────────────────────┘
```

- **`atoms/memoryrovol/`** —— AgentRT 运行时内的 bridge API 契约。
  bridge 声明一组弱符号（`memoryrovol_init`、`memoryrovol_l1_*`、`memoryrovol_l2_*`、
  `memoryrovol_l3_*`、`memoryrovol_l4_*` 等）。MemoryRovol 在
  `src/memoryrovol_bridge_api.c` 中提供匹配的**强**符号定义，内部转调到公共
  `agentrt_memoryrov_*` API。若未链接 MemoryRovol，弱符号解析为 `NULL`，bridge
  降级到内置开源提供者（仅 L1 + L2）。
- **`agentrt.h`** —— 运行时公共头文件树，通过 `AGENTRT_ROOT` CMake 变量定位。
  构建自动检测伞仓布局（`OpenAirymax/`）、管理仓布局（`OpenAirymax/agentrt/`）
  与独立 stub 布局（`agentrt-stubs/`）。
- **系统库** —— `libssl-dev`、`libcurl4-openssl-dev`、`libcjson-dev`、
  `libyaml-dev`、`libsqlite3-dev`、`libfaiss-dev`、`pkg-config`
  （通过 CMake `find_package` / `pkg_check_modules` 解析）。

## 下游消费者

- **AgentRT 运行时本身** —— 在配置 `-DAGENTRT_WITH_MEMORYROVOL=ON` 时链接 MemoryRovol。
  链接期，`memoryrovol_bridge_api.c` 中的强符号覆盖 CoreLoopThree bridge 声明的弱符号，
  所有 memory 系统调用都路由到 MemoryRovol。
- **`products/docker`** —— 将链接好的 AgentRT 运行时打包为 OCI 镜像
  （`Dockerfile.kernel` / `Dockerfile.daemon`）。容器化构建可通过同一 CMake 选项启用 MemoryRovol。
- **`products/desktop`** —— 终端用户在运行时构建时链接了 MemoryRovol 后，通过桌面客户端的
  记忆系统工作区（检索、演化、清理）消费启用 MemoryRovol 的运行时。
- **Airymax Hub 伞仓** —— 在 `feature/official-hubs-01` 分支上将本叶子仓作为 git 子模块固定。
  子模块远程指向 `spharx` 组织，而非 `openairymax`。

## 构建 / 安装

### 前置条件

- CMake ≥ 3.20
- C 2011 编译器（推荐 GCC 12+ 或 Clang 16+）
- AgentRT 运行时源码树（或 `agentrt-stubs/`），可通过 `AGENTRT_ROOT` 或同级目录访问
- 系统库：`libssl-dev`、`libcurl4-openssl-dev`、`libcjson-dev`、`libyaml-dev`、
  `libsqlite3-dev`、`libfaiss-dev`、`pkg-config`
- 有效的 MemoryRovol License Key（用于 PRO_LIB / Pro / Enterprise 层级）

### 从源码构建（PRO 模式）

```bash
# 1. 克隆（叶子仓位于 feature/official-hubs-01 分支）
git clone -b feature/official-hubs-01 git@atomgit.com:spharx/memoryrovol.git
cd memoryrovol

# 2. 指向 AgentRT 运行时头文件
export AGENTRT_ROOT=/path/to/OpenAirymax     # 自动检测伞仓布局

# 3. 配置（从源码全量构建 L1-L4）
cmake -S . -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_TESTS=ON \
    -DWARNINGS_AS_ERRORS=ON

# 4. 构建并测试
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# 5. 安装（头文件 + 库）
cmake --install build --prefix /opt/agentos/memoryrovol
```

### 链接预编译商业库（PRO_LIB 模式）

外部客户推荐模式 —— 闭源二进制以剥离符号、可选混淆的静态库形式交付。

```bash
# 将交付制品放到可访问路径
cp libmemoryrovol_pro.a /opt/agentos/memoryrovol/lib/

cmake -S . -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DMEMORYROVOL_PRO_LIB=/opt/agentos/memoryrovol/lib/libmemoryrovol_pro.a

cmake --build build --parallel
```

### 开源基线（OSS 模式）

仅从源码构建 L1 + L2，从安装树排除商业 L3/L4/遗忘头文件。用于复现运行时内置提供者
中的开源基线。

```bash
cmake -S . -B build -G Ninja -DMEMORYROVOL_OSS=ON -DBUILD_TESTS=ON
cmake --build build --parallel
```

### 集成进 AgentRT 运行时

构建 AgentRT 本身时设置 `AGENTRT_WITH_MEMORYROVOL` CMake 选项即可接入 MemoryRovol：

```bash
# 在 AgentRT 运行时构建中
cmake -S agentrt -B build-agentrt \
    -DAGENTRT_WITH_MEMORYROVOL=ON \
    -DMemoryRovol_DIR=/opt/agentos/memoryrovol/lib/cmake/memoryrovol

cmake --build build-agentrt --parallel
```

### 产出预编译商业库

```bash
# 内部使用 —— 完整流水线：构建 → strip →（可选）OLLVM → 打包
./scripts/precompile.sh --ci --platform linux
# 制品写入 scripts/artifacts/
```

### 许可证配置

从 `license@spharx.cn` 获取 License Key 后，放置到运行时搜索的路径
（默认 `/etc/agentos/memoryrovol.lic`，可通过 `agentrt_license_init()` 或
`MEMORYROVOL_LICENSE_PATH` 环境变量覆盖）。constructor 离线验证 RSA-4096 签名，
填充内存中的 `agentrt_license_status_t` 结构体，在运行时门控 L3/L4 功能标志位。

### 分支策略

- 叶子仓活跃开发分支：**`feature/official-hubs-01`**
- 管理仓（`products/`）通过 git 子模块指针跟踪同一分支。子模块远程指向
  `spharx` 组织，而非 `openairymax`。

## 许可证

MemoryRovol 是**闭源商业软件**，受 **SPHARX MemoryRovol 终端用户许可协议 v1.0**
（2026 年 7 月 4 日生效）治理。

- **SPDX 标识符**：`LicenseRef-SPHARX-MemoryRovol-EULA-1.0`
- **许可方**：SPHARX Ltd.
- **授权**：非独占、不可转让、可撤销、有限的权利，仅以目标代码形式在授权层级允许的
  实例数上使用软件。
- **限制**：不得反向工程、反编译、修改、再分发、再许可或创作衍生作品；不得用于构建
  竞争性记忆管理、缓存或优化产品；License Key 绑定被许可方，不得共享。
- **担保**：按"现状"提供，不附任何担保；责任上限为前 12 个月已付许可费。
- **终止**：重大违约、资不抵债或越权使用时许可方可立即终止。终止后，被许可方须在
  10 个工作日内停止使用并销毁所有副本。
- **适用法律**：SPHARX Ltd. 注册地法律；争议由 ICC 以英语进行有约束力仲裁。

完整 EULA 文本见 [`LICENSE`](LICENSE) 文件。构建脚本（`scripts/*.sh`）与
`CMakeLists.txt` 本身以 AGPL v3 + Apache 2.0 双许可证分发（它们是构建工具，非被许可软件）；
其产出的预编译库仍为闭源商业。

```
仓库:    git@atomgit.com:spharx/memoryrovol.git
分支:    feature/official-hubs-01
SPDX:    LicenseRef-SPHARX-MemoryRovol-EULA-1.0
```

许可证咨询、License Key 签发或技术支持：

```
SPHARX Ltd.
Email: license@spharx.cn
Web:   https://spharx.cn/airymax/memoryrovol
```

Copyright (c) 2025-2026 SPHARX Ltd. All Rights Reserved.

*"From data intelligence emerges."*

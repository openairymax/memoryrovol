<div align="center">

# Airymax MemoryRovol

> Commercial memory provider for the Airymax AI Agent Runtime Platform —
> implements the full L1–L4 memory stratification as a closed-source,
> pluggable C library that the AgentRT runtime links at build time through
> the `airy_atoms` bridge interface.

**Language:** English | [简体中文](README_zh.md)

Powered by SPHARX · "From data intelligence emerges."

[![Version](https://img.shields.io/badge/version-0.1.2-5a6b7e)](https://atomgit.com/openairymax/memoryrovol/releases)
[![License](https://img.shields.io/badge/license-SPHARX%20EULA%20v1.0-cc0000)](LICENSE)
[![Branch](https://img.shields.io/badge/branch-main-6f42c1)](https://atomgit.com/openairymax/memoryrovol)

[![Language](https://img.shields.io/badge/language-C%202011-00599C?logo=c&logoColor=white)](https://en.wikipedia.org/wiki/C_(programming_language))
[![Build](https://img.shields.io/badge/build-CMake%203.20+-064F8C?logo=cmake&logoColor=white)](https://cmake.org)
[![Tier](https://img.shields.io/badge/tier-Trial%20%7C%20Pro%20%7C%20Enterprise%20%7C%20Enterprise%2B-8A2BE2)](LICENSE)

</div>

---

> ⚠️ **Closed-source commercial product.**
> MemoryRovol is **not** covered by the AGPL v3 + Apache 2.0 dual license used
> by the rest of the Airymax platform. It is distributed under the
> **SPHARX Commercial EULA v1.0**
> (`LicenseRef-SPHARX-MemoryRovol-EULA-1.0`). The repository is hosted under
> the **`openairymax`** organization on AtomGit for distribution and issue
> tracking, but the software itself is proprietary. Use requires a valid
> License Key tied to an Authorization Tier. See [License](#license) and the
> [LICENSE](LICENSE) file for details.

---

## Overview

**MemoryRovol** is the commercial memory provider for Airymax. It implements
the **full L1–L4 memory stratification** of the Airymax four-layer memory
architecture — L1 Raw, L2 Feature, L3 Structure, and L4 Pattern — as a
precompiled, license-gated C static library (`.a` / `.lib`) that is linked
into the AgentRT runtime at build time. The `airy_atoms` bridge interface
exposes MemoryRovol's strong `airy_mr_*` symbols to the runtime; in-tree
consumers such as the semantic-cache dispatch layer reference the L2 vector
entry points through `__attribute__((weak))` and bind them at link time. When
MemoryRovol is absent, those references stay unresolved and the consumer keeps
its own P0 bigram Jaccard route.

It is one of the three leaf repositories under the
[`products/`](https://atomgit.com/openairymax/products) management repo,
alongside `desktop` (personal client) and `docker` (deployment image).
MemoryRovol is a standalone CMake-built C library (`agentos-memoryrovol`)
with a four-layer architecture, an LRU cache, memory swap (hot/warm/cold
tiers), forgetting decay, a retrieval engine, and license enforcement
(RSA-4096 offline verification with a four-tier authorization model:
Trial / Pro / Enterprise / Enterprise+).

MemoryRovol targets integrators, OEMs and enterprise customers who need
knowledge graph (L3) and topology-driven pattern discovery (L4) capabilities
beyond the open-source L1/L2 baseline. The closed-source binary is delivered
as a stripped static library.

## Directory Structure

```
memoryrovol/
├── include/                          # Public C headers
│   ├── memoryrovol.h                 #   Main API (airy_mr_*)
│   ├── layer1_raw.h                  #   L1 interface
│   ├── layer2_feature.h              #   L2 interface
│   ├── layer3_structure.h            #   L3 interface (commercial)
│   ├── layer4_pattern.h              #   L4 interface (commercial)
│   ├── retrieval.h                   #   Retrieval interface
│   ├── forgetting.h                  #   Forgetting (Ebbinghaus / linear / adaptive-λ)
│   ├── memory_swap.h                 #   Hot/warm/cold tier swap
│   ├── vector_store.h                #   Vector store abstraction
│   ├── llm_client.h                  #   LLM client (embedding / rerank)
│   ├── cross_layer_event.h           #   Cross-layer event queue
│   ├── license.h                     #   License verification (RSA-4096, 4 tiers)
│   ├── logger.h  config.h
│   ├── memory_compat.h  observability_compat.h
│   └── memory_swap_test.h
│
├── src/                              # Implementation
│   ├── memoryrovol.c                 #   Public API + lifecycle
│   ├── memoryrovol_bridge_api.c      #   memoryrovol_* shim over airy_mr_*
│   ├── memoryrovol_internal.h
│   ├── layer1_raw/                   #   L1 implementation
│   │   ├── storage.c  metadata.c  compression.c  serialization.c
│   │   ├── layer1_raw_io.c  async_storage_engine.c  advanced_storage*.c
│   │   └── layer1_raw_queue.c
│   ├── layer2_feature/               #   L2 implementation
│   │   ├── embedder.c  similarity.c  index.c  bm25.c
│   ├── layer3_structure/             #   L3 implementation (commercial)
│   │   ├── graph.c  relation.c  binder.c  unbinder.c  sequence.c
│   ├── layer4_pattern/               #   L4 implementation (commercial)
│   │   ├── clustering.c  miner.c  miner_discover.c  validator.c
│   │   ├── persistence.c  persistence_io.c  layer4_pattern.c
│   ├── retrieval/                    #   Retrieval engine
│   │   ├── retrieval.c  attractor.c  rerank.c  energy.c  cache.c  mount.c
│   ├── forgetting/                   #   Forgetting engine
│   │   ├── decay.c  prune.c  archive.c  revive.c
│   ├── license.c                     #   License enforcement
│   ├── llm_client.c                  #   LLM client
│   ├── memory_swap.c                 #   Hot/warm/cold swap engine
│   ├── lru_cache.c  memory_pool.c  memory_optimizer.c
│   ├── garbage_collector.c  frag_monitor.c  monitoring.c  monitoring_metrics.c
│   ├── vector_store.c  config.c  cross_layer_event_queue.c
│   └── CMakeLists.txt
│
├── tests/                            # Test suite (built with BUILD_TESTS=ON)
│   ├── test_layer1_raw.c             #   L1 unit tests
│   ├── test_layer2_feature.c         #   L2 unit tests
│   ├── test_layer3_structure.c       #   L3 unit tests (gated)
│   ├── test_layer4_pattern.c         #   L4 unit tests (gated)
│   ├── test_retrieval.c  test_forgetting.c  test_memory_swap.c
│   ├── test_license.c  test_license_gating.c
│   ├── test_l1_throughput_bench.c  test_l2_embedding_recall.c
│   ├── test_l3_graph_perf.c  test_l4_clustering_quality.c
│   ├── e2e_l3_l4.c                   #   End-to-end L3+L4 integration
│   ├── test_full_stack_integration.c
│   └── CMakeLists.txt
│
├── tools/                            # License tooling (PRO build only)
│   ├── license_sign.c                #   RSA-4096 license signer
│   ├── license_signer.c              #   CLI front-end
│   └── CMakeLists.txt
│
├── scripts/                          # Build pipeline scripts
│   ├── precompile.sh                 #   Build precompiled commercial .a/.lib
│   ├── test_build_modes.sh           #   Verify OSS / PRO / PRO_LIB modes
│   └── pipeline/                     #   CI pipeline helpers
│
├── docs/                             # Documentation centre
│   ├── README.md                     #   Doc index
│   ├── architecture/                 #   Architecture docs
│   ├── api/                          #   API reference
│   └── design/                       #   Algorithm design docs
│                                     #     (MemorySwap, similarity, forgetting,
│                                     #      DBSCAN, rerank, LRU, time slicing…)
│
├── .github/                          # CI workflows
├── .clang-format  .editorconfig  .gitattributes  .git-blame-ignore-revs
├── .pre-commit-config.yaml
├── CMakeLists.txt                    # Top-level build (project agentos-memoryrovol)
├── LICENSE                           # SPHARX Commercial EULA v1.0
├── NOTICE                            # Copyright & third-party notice
├── README.md                         # This file
└── README_zh.md                      # 简体中文版
```

## Features / Components

### Memory Stratification

Airymax defines a four-layer memory architecture. MemoryRovol provides the
**full L1–L4** stack; the open-source runtime covers only the L1/L2 baseline.

| Layer | Name | Storage | License | Provider |
|-------|------|---------|---------|----------|
| **L1** | Raw Layer | File system + SQLite | AGPL v3 + Apache 2.0 (open-source) | Built-in runtime provider |
| **L2** | Feature Layer | FAISS vector index | AGPL v3 + Apache 2.0 (open-source) | Built-in runtime provider |
| **L3** | Structure Layer | Knowledge graph (entities, relations) | **SPHARX EULA v1.0 (commercial)** | **MemoryRovol** |
| **L4** | Pattern Layer | TDA + HDBSCAN clustering | **SPHARX EULA v1.0 (commercial)** | **MemoryRovol** |

```
                    ┌──────────────────────┐
                    │  Application Layer   │
                    └──────────┬───────────┘
                               │
                    ┌──────────▼───────────┐
                    │   Retriever          │
                    │   Attractor network  │
                    │   Cascaded retrieval │
                    └──────────┬───────────┘
                               │
   ┌──────────────────────────┼──────────────────────────┐
   │                          │                          │
   ▼                          ▼                          ▼
┌─────────────┐      ┌────────────────┐      ┌──────────────────┐
│ L1: Raw     │      │ L2: Feature    │      │ L3: Structure    │
│ (open-src)  │      │ (open-src)     │      │ (MemoryRovol)    │
│ Filesystem  │      │ FAISS vectors  │      │ Knowledge graph  │
│ SQLite      │      │ Semantic embed │      │ Relation reasoning│
└─────────────┘      └────────────────┘      └──────────────────┘
                                                       │
                                                       ▼
                                            ┌──────────────────┐
                                            │ L4: Pattern      │
                                            │ (MemoryRovol)    │
                                            │ TDA, HDBSCAN     │
                                            │ Behaviour modes  │
                                            └──────────────────┘
```

- **L3 — Structure Layer (commercial)**: stores structured knowledge
  representations and the relations between entities, forming a knowledge
  graph that supports path discovery and relational reasoning. Powers concept
  association, causal inference and knowledge-level retrieval.
- **L4 — Pattern Layer (commercial)**: topmost abstraction layer. Discovers
  and persists deep behavioural and topological patterns through Topological
  Data Analysis (TDA) and HDBSCAN hierarchical clustering, with continuous
  self-evolution as data accumulates. Outputs behaviour modes, trend rules
  and anomaly detectors.

### Retrieval Engine

MemoryRovol ships multiple retrieval strategies that can be combined:

- **Attractor-network retrieval** — reconstructs complete memories from
  partial cues, mimicking brain attractor dynamics.
- **Cascaded retrieval** — searches L4 → L3 → L2 → L1, returning the
  highest-level abstract match first.
- **Hybrid search** — fuses semantic (L2), structural (L3), recency and
  pattern (L4) scores with configurable weights.

### Build Modes

| Mode | CMake option | Layers built | Output | Use case |
|------|--------------|--------------|--------|----------|
| **OSS** | `-DMEMORYROVOL_OSS=ON` | L1 + L2 only (no L3/L4/forgetting) | Static / shared lib from source | Open-source baseline; headers exclude L3/L4/forgetting/binder |
| **PRO (from source)** | _(default)_ | L1 + L2 + L3 + L4 + forgetting | Static / shared lib from source | Integrators with source access |
| **PRO_LIB** | `-DMEMORYROVOL_PRO_LIB=/path/to/libmemoryrovol_pro.a` | Links precompiled commercial library | Imports the `.a`/`.lib` as-is | External customer delivery — closed-source binary with full L1–L4 |

OSS and PRO_LIB are mutually exclusive; setting both is a fatal CMake error.

### Authorization Tiers (runtime gating)

The runtime license verifier (`include/license.h`) enforces a four-tier
authorization model. Each License Key is RSA-4096 signed and verified offline
via a `__attribute__((constructor))` initialiser:

| Tier | Level enum | Capabilities |
|------|------------|--------------|
| **Trial** | `AIRY_LICENSE_TRIAL` (0) | Time-limited evaluation (14 days), 100-record cap, 3-second write delay, L1+L2 only |
| **Pro** | `AIRY_LICENSE_PRO` (1) | Single-instance production; L3 unlocked |
| **Enterprise** | `AIRY_LICENSE_ENTERPRISE` (2) | Multi-instance deployment; L4 unlocked |
| **Enterprise+** | `AIRY_LICENSE_ENTERPRISE_PLUS` (3) | Unlimited deployment with priority support; all features |

License IDs are bound to the customer and may not be shared, redistributed,
sublicensed or transferred. The signing tooling lives in `tools/`.

### Tech Stack & Dependencies

| Layer | Technology |
|-------|-----------|
| Language | C 2011 (POSIX.1-2008 / XSI 700) |
| Build | CMake ≥ 3.20 + Ninja / Make |
| Vector index | FAISS (IVF / HNSW / Flat) |
| Storage | SQLite3 (L1 raw) |
| Serialization | cJSON, libyaml |
| Networking | libcurl (LLM client) |
| Crypto | OpenSSL (RSA-4096 license signing) |
| Threading | pthreads |
| Observability | OpenTelemetry tracing (optional, `ENABLE_TRACING=ON`) |
| Embeddings | Sentence Transformers (optional, `USE_SENTENCE_TRANSFORMERS=ON`) |
| Security hardening | `-fstack-protector-strong`, `_FORTIFY_SOURCE=2`, `-fPIE`, `-Wl,-z,relro,-z,now`, `-pie`, `-Wformat -Wformat-security`, `-fno-omit-frame-pointer` |
| Compliance | `AIRY_COMPLIANCE_STRICT` poisons banned functions (force-include) |

## Upstream Dependencies

```
   ┌─────────────────────────────────────────────┐
   │  AiryMaxRT atom build (agentrt/atoms)       │
   │  CMake option AIRY_WITH_MEMORYROVOL=ON      │
   └────────────────────┬────────────────────────┘
                        │ airy_atoms INTERFACE bridge
                        ▼
   ┌─────────────────────────────────────────────┐
   │     products/memoryrovol (this repo)        │
   │   airy_mr_*                 ← strong sym    │
   │   L1 Raw + L2 Feature       ← open-source   │
   │   L3 Structure + L4 Pattern ← commercial    │
   └────────────────────┬────────────────────────┘
                        │ airy_mr_l2_* weak refs resolved at link time
                        ▼
   ┌─────────────────────────────────────────────┐
   │  AgentRT runtime consumers                  │
   │  e.g. rs_semantic_cache keeps its P0 bigram │
   │  Jaccard route when MemoryRovol is absent   │
   │  → shipped by products/docker images        │
   │  → shipped by products/desktop client       │
   └─────────────────────────────────────────────┘
```

- **`atoms/memory/memoryrovol/`** — the INTERFACE bridge inside `airy_atoms`.
  When `AIRY_WITH_MEMORYROVOL=ON`, it links the `airy_memoryrovol` static
  library into the atom aggregate, exposing MemoryRovol's strong `airy_mr_*`
  symbols. In-tree consumers such as `rs_semantic_cache` declare the L2 vector
  entry points (`airy_mr_l2_create` / `_destroy` / `_add` / `_remove` /
  `_search`) as `__attribute__((weak))`; when MemoryRovol is absent, those
  references resolve to `NULL` and the consumer keeps its own P0 bigram
  Jaccard route.
- **`src/memoryrovol_bridge_api.c`** — optional `memoryrovol_*` shim symbols
  layered over the public `airy_mr_*` API, retained for out-of-tree
  integrators. No in-tree AgentRT consumer references them any longer: the
  0.1.19 C3 double-stack collapse retired the former CoreLoopThree bridge.
- **`agentrt.h`** — the runtime's public header tree, located via the
  `AGENTRT_ROOT` CMake variable. The build auto-detects the umbrella
  workspace layout, the `agentrt` management-repo layout, and the standalone
  stub layout (`agentrt-stubs/`).
- **System libraries** — `libssl-dev`, `libcurl4-openssl-dev`, `libcjson-dev`,
  `libyaml-dev`, `libsqlite3-dev`, `libfaiss-dev`, `pkg-config` (resolved via
  CMake `find_package` / `pkg_check_modules`).

## Downstream Consumers

- **AgentRT runtime itself** — links MemoryRovol when configured with
  `-DAIRY_WITH_MEMORYROVOL=ON` (the default). The `airy_atoms` bridge interface
  adds the `airy_memoryrovol` library to the atom link closure; consumers that
  hold weak `airy_mr_l2_*` references bind them at link time, so L2 vector
  search is served by MemoryRovol whenever it is present. There is no runtime
  backend switch — the 0.1.19 C3 collapse removed `AIRY_MEMORY_BACKEND`, and
  the simple presence of the library decides the path.
- **`products/docker`** — packages the linked AgentRT runtime into OCI images
  (`Dockerfile.kernel` / `Dockerfile.daemon`). MemoryRovol can be enabled in
  the containerized build via the same CMake option.
- **`products/desktop`** — end users consume the MemoryRovol-enabled runtime
  through the desktop client's Memory System workspace (retrieval, evolution,
  cleanup) once the runtime is built with MemoryRovol linked.
- **Airymax products umbrella** — pins this leaf repo as a git submodule on
  the `main` branch. The submodule remote points at
  `https://atomgit.com/openairymax/memoryrovol.git`.

## Build / Installation

### Prerequisites

- CMake ≥ 3.20
- A C 2011 compiler (GCC 12+ or Clang 16+ recommended)
- The AgentRT runtime source tree (or `agentrt-stubs/`) reachable via
  `AGENTRT_ROOT` or as a sibling directory
- System libraries: `libssl-dev`, `libcurl4-openssl-dev`, `libcjson-dev`,
  `libyaml-dev`, `libsqlite3-dev`, `libfaiss-dev`, `pkg-config`
- A valid MemoryRovol License Key (for PRO_LIB / Pro / Enterprise tiers)

### Build from source (PRO mode)

```bash
# 1. Clone
git clone https://atomgit.com/openairymax/memoryrovol.git
cd memoryrovol

# 2. Point at the AgentRT runtime headers
export AGENTRT_ROOT=/path/to/airymax-workspace   # umbrella layout auto-detected

# 3. Configure (full L1–L4 build from source)
cmake -S . -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_TESTS=ON \
    -DWARNINGS_AS_ERRORS=ON

# 4. Build & test
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# 5. Install (header + library)
cmake --install build --prefix /opt/agentos/memoryrovol
```

### Link the precompiled commercial library (PRO_LIB mode)

This is the recommended mode for external customers — the closed-source
binary is delivered as a stripped static library.

```bash
# Place the delivered artifact somewhere accessible
cp libmemoryrovol_pro.a /opt/agentos/memoryrovol/lib/

cmake -S . -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DMEMORYROVOL_PRO_LIB=/opt/agentos/memoryrovol/lib/libmemoryrovol_pro.a

cmake --build build --parallel
```

### Open-source baseline (OSS mode)

Builds only L1 + L2 from source, excluding the commercial L3/L4/forgetting
headers from the install tree. Useful for reproducing the open-source
baseline independently of the commercial layers.

```bash
cmake -S . -B build -G Ninja -DMEMORYROVOL_OSS=ON -DBUILD_TESTS=ON
cmake --build build --parallel
```

### Integration into the AgentRT runtime

MemoryRovol is wired into the runtime with the `AIRY_WITH_MEMORYROVOL` CMake
option when building AgentRT itself (enabled by default; when the MemoryRovol
sources are absent the weak `airy_mr_l2_*` references stay unresolved and each
consumer keeps its built-in P0 route):

```bash
# Inside the AgentRT runtime build
cmake -S agentrt -B build-agentrt -DAIRY_WITH_MEMORYROVOL=ON
cmake --build build-agentrt --parallel
```

There is no separate backend selector: `AIRY_MEMORY_BACKEND` was removed in
the 0.1.19 C3 collapse, so linking (or not linking) `airy_memoryrovol` alone
decides whether L2 vector search is served by MemoryRovol.

### Producing a precompiled commercial library

```bash
# Full pipeline: build → strip → (optional) obfuscation → package
./scripts/precompile.sh --ci --platform linux
# Artifacts written to the configured output directory
```

### License provisioning

After obtaining a License Key from SPHARX, place it at the path the runtime
searches. The default lookup path is
`$XDG_CONFIG_HOME/memoryrovol/license.lic` (falling back to
`~/.config/memoryrovol/license.lic`), and can be overridden by passing an
explicit path to `airy_mr_license_init()` or `airy_mr_license_reload()`. The
constructor verifies the RSA-4096 signature offline and populates the
in-memory `airy_mr_license_status_t` struct that gates L3/L4 feature flags at
runtime.

### Branch Strategy

- Repository active development branch: **`main`**
- The products management repo pins this leaf repo as a git submodule on the
  same branch. The submodule remote points at
  `https://atomgit.com/openairymax/memoryrovol.git`.

## License

MemoryRovol is **closed-source commercial software** governed by the
**SPHARX End User License Agreement for MemoryRovol, Version 1.0**
(effective July 4, 2026).

- **SPDX identifier**: `LicenseRef-SPHARX-MemoryRovol-EULA-1.0`
- **Licensor**: SPHARX Ltd.
- **Grant**: Non-exclusive, non-transferable, revocable, limited right to use
  the Software in object-code form only, on the number of instances permitted
  by the Licensee's Authorization Tier.
- **Restrictions**: No reverse engineering, decompilation, modification,
  redistribution, sublicensing, or creation of derivative works. No use to
  build a competing memory management, caching or optimisation product. The
  License Key is bound to the Licensee and may not be shared.
- **Warranty**: Provided "AS IS" without warranties of any kind; liability
  capped at the license fees paid in the preceding twelve months.
- **Termination**: Licensor may terminate immediately on material breach,
  insolvency, or scope violation. Upon termination, Licensee must cease use
  and destroy all copies within ten business days.
- **Governing law**: Laws of SPHARX Ltd.'s jurisdiction of incorporation;
  disputes resolved by ICC binding arbitration in English.

The full EULA text is in the [`LICENSE`](LICENSE) file.

```
Repository:  https://atomgit.com/openairymax/memoryrovol.git
Branch:      main
SPDX:        LicenseRef-SPHARX-MemoryRovol-EULA-1.0
```

For license inquiries, License Key issuance or technical support:

```
SPHARX Ltd.
Email: license@spharx.cn
Web:   https://spharx.cn/airymax/memoryrovol
```

Copyright (c) 2025-2026 SPHARX Ltd. All Rights Reserved.

*"From data intelligence emerges."*

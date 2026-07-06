<div align="center">

# Airymax MemoryRovol

> Commercial memory provider for the Airymax AI Agent Runtime Platform —
> implements the L3 (Structure) and L4 (Pattern) memory layers as a
> closed-source, pluggable C library that links into the AgentRT runtime via
> the weak-symbol bridge API.

**Language:** English | [简体中文](README_zh.md)

Powered by SPHARX · "From data intelligence emerges."

[![Version](https://img.shields.io/badge/version-0.1.1-5a6b7e)](https://atomgit.com/spharx/memoryrovol/releases)
[![License](https://img.shields.io/badge/license-SPHARX%20EULA%20v1.0-cc0000)](LICENSE)
[![Branch](https://img.shields.io/badge/branch-feature%2Fofficial--hubs--01-6f42c1)](https://atomgit.com/spharx/memoryrovol)

[![Language](https://img.shields.io/badge/language-C%202011-00599C?logo=c&logoColor=white)](https://en.wikipedia.org/wiki/C_(programming_language))
[![Build](https://img.shields.io/badge/build-CMake%203.20+-064F8C?logo=cmake&logoColor=white)](https://cmake.org)
[![Tier](https://img.shields.io/badge/tier-Trial%20%7C%20Pro%20%7C%20Enterprise%20%7C%20Enterprise%2B-8A2BE2)](LICENSE)

</div>

---

> ⚠️ **Closed-source commercial product.**
> MemoryRovol is **not** covered by the AGPL v3 + Apache 2.0 dual license used
> by the rest of the Airymax platform. It is governed by the
> **SPHARX Commercial EULA v1.0** (`LicenseRef-SPHARX-MemoryRovol-EULA-1.0`)
> and belongs to the **`spharx`** organization (not `openairymax`).
> Use requires a valid License Key tied to an Authorization Tier. See
> [§9 License](#9-license) and the [LICENSE](LICENSE) file for details.

---

## 1. Module Positioning

**MemoryRovol** is the commercial memory provider for Airymax. It implements
the **L3 (Structure)** and **L4 (Pattern)** layers of the Airymax four-layer
memory architecture as a precompiled, license-gated C static library (`.a` /
`.lib`) that is linked into the AgentRT runtime at build time. When the runtime
loads, the CoreLoopThree bridge resolves MemoryRovol through a weak-symbol
contract — if MemoryRovol is linked, the bridge routes memory calls to it; if
not, the bridge transparently falls back to the runtime's built-in open-source
provider (which covers only L1 and L2).

- **Role**: One of the three leaf repositories under the
  [`products/`](https://atomgit.com/openairymax/products) management repo,
  alongside `desktop` (personal client) and `docker` (deployment image). Unlike
  the other two, it lives under the **`spharx`** organization and ships under a
  commercial EULA.
- **Audience**: Integrators, OEMs and enterprise customers who need knowledge
  graph (L3) and topology-driven pattern discovery (L4) capabilities beyond the
  open-source L1/L2 baseline.
- **Scope**: A standalone CMake-built C library (`agentos-memoryrovol`) with a
  four-layer architecture, an LRU cache, memory swap (hot/warm/cold tiers),
  forgetting decay, a retrieval engine, license enforcement (RSA-4096 offline
  verification), and a bridge compatibility shim that exposes the strong
  symbols the CoreLoopThree bridge expects.

### Upstream / Downstream

```
   ┌─────────────────────────────────────────────┐
   │  atoms/memoryrovol/  (bridge API, weak sym) │
   │  CoreLoopThree bridge in AgentRT runtime    │
   └────────────────────┬────────────────────────┘
                        │ weak symbols resolved at link time
                        ▼
   ┌─────────────────────────────────────────────┐
   │     products/memoryrovol (this repo)        │
   │   memoryrovol_bridge_api.c  ← strong sym    │
   │   agentrt_memoryrov_*       ← public API    │
   │   L3 Structure Layer        ← commercial    │
   │   L4 Pattern Layer          ← commercial    │
   └────────────────────┬────────────────────────┘
                        │ AGENTRT_WITH_MEMORYROVOL=ON (CMake)
                        ▼
   ┌─────────────────────────────────────────────┐
   │  AgentRT runtime (sdk/agentrt)              │
   │  → consumed by products/docker images       │
   │  → consumed by products/desktop client      │
   └─────────────────────────────────────────────┘
```

- **Upstream**:
  - `atoms/memoryrovol/` — the bridge API contract inside the AgentRT runtime.
    The bridge declares a set of weak symbols (`memoryrovol_init`,
    `memoryrovol_l1_*`, `memoryrovol_l2_*`, `memoryrovol_l3_*`,
    `memoryrovol_l4_*`, …). MemoryRovol provides the matching **strong**
    symbol definitions in `src/memoryrovol_bridge_api.c`, which transpose
    internally to the public `agentrt_memoryrov_*` API. Without MemoryRovol,
    the weak symbols resolve to `NULL` and the bridge falls back to the
    built-in open-source provider (L1 + L2 only).
  - `agentrt.h` — the runtime's public header tree, located via the
    `AGENTRT_ROOT` CMake variable (umbrella layout, `agentrt/` management repo
    layout, or `agentrt-stubs/` standalone stub layout are all auto-detected).
- **Downstream**:
  - The AgentRT runtime itself, which links MemoryRovol when configured with
    `-DAGENTRT_WITH_MEMORYROVOL=ON`. The resulting runtime is then packaged by
    `products/docker` into OCI images and consumed by `products/desktop` end
    users.

## 2. Memory Stratification

Airymax defines a four-layer memory architecture. MemoryRovol is the
**commercial** half; the open-source runtime covers the baseline:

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

### L3 — Structure Layer (commercial)

Stores structured knowledge representations and the relations between
entities, forming a knowledge graph that supports path discovery and
relational reasoning. Powers concept association, causal inference and
knowledge-level retrieval.

### L4 — Pattern Layer (commercial)

Topmost abstraction layer. Discovers and persists deep behavioural and
topological patterns in the data through Topological Data Analysis (TDA) and
HDBSCAN hierarchical clustering, with continuous self-evolution as data
accumulates. Outputs behaviour modes, trend rules and anomaly detectors.

### Retrieval

MemoryRovol ships multiple retrieval strategies that can be combined:

- **Attractor-network retrieval** — reconstructs complete memories from
  partial cues, mimicking brain attractor dynamics.
- **Cascaded retrieval** — searches L4 → L3 → L2 → L1, returning the
  highest-level abstract match first.
- **Hybrid search** — fuses semantic (L2), structural (L3), recency and
  pattern (L4) scores with configurable weights.

## 3. Directory Structure

```
memoryrovol/
├── include/                          # Public C headers
│   ├── memoryrovol.h                 #   Main API (agentrt_memoryrov_*)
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
│   └── memory_swap_test.h
│
├── src/                              # Implementation (closed-source binary)
│   ├── memoryrovol.c                 #   Public API + lifecycle
│   ├── memoryrovol_bridge_api.c      #   Strong symbols for CoreLoopThree bridge
│   ├── memoryrovol_provider.c        #   Provider registration
│   ├── memoryrovol_internal.h
│   ├── layer1_raw/                   #   L1 implementation
│   ├── layer2_feature/               #   L2 implementation
│   ├── layer3_structure/             #   L3 implementation (commercial)
│   ├── layer4_pattern/               #   L4 implementation (commercial)
│   ├── retrieval/                    #   Retrieval engine
│   ├── forgetting/                   #   Forgetting engine
│   ├── license.c                     #   License enforcement
│   ├── llm_client.c                  #   LLM client
│   ├── memory_swap.c                 #   Hot/warm/cold swap engine
│   ├── lru_cache.c  memory_pool.c  memory_optimizer.c
│   ├── garbage_collector.c  frag_monitor.c  monitoring.c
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
├── README.md                         # This file
└── README_zh.md                      # 简体中文版
```

## 4. Build Modes

The CMake build supports three mutually exclusive modes that determine which
layers are compiled and how the binary is delivered:

| Mode | CMake option | Layers built | Output | Use case |
|------|--------------|--------------|--------|----------|
| **OSS** | `-DMEMORYROVOL_OSS=ON` | L1 + L2 only (no L3/L4/forgetting) | Static / shared lib from source | Open-source baseline; headers exclude L3/L4/forgetting/binder |
| **PRO (from source)** | _(default)_ | L1 + L2 + L3 + L4 + forgetting | Static / shared lib from source | Internal SPHARX builds, integrators with source access |
| **PRO_LIB** | `-DMEMORYROVOL_PRO_LIB=/path/to/libmemoryrovol_pro.a` | Links precompiled commercial library | Imports the `.a`/`.lib` as-is | External customer delivery — closed-source binary with full L1-L4 |

OSS and PRO_LIB are mutually exclusive; setting both is a fatal CMake error.
The precompiled commercial library is produced by
`scripts/precompile.sh`, which performs a full source build, strips debug
symbols, optionally applies OLLVM obfuscation, and packages the library with
headers and a version manifest for customer delivery.

### Authorization Tiers (runtime gating)

The runtime license verifier (`include/license.h`) enforces a four-tier
authorization model. Each License Key is RSA-4096 signed and verified offline
via a `__attribute__((constructor))` initialiser:

| Tier | Level enum | Capabilities |
|------|------------|--------------|
| **Trial** | `AGENTRT_LICENSE_TRIAL` (0) | Time-limited evaluation (30 days), 100-record cap, 3-second delay, L1+L2 only |
| **Pro** | `AGENTRT_LICENSE_PRO` (1) | Single-instance production; L3 unlocked |
| **Enterprise** | `AGENTRT_LICENSE_ENTERPRISE` (2) | Multi-instance deployment; L4 unlocked |
| **Enterprise+** | `AGENTRT_LICENSE_ENTERPRISE_PLUS` (3) | Unlimited deployment with priority support; all features |

License IDs are bound to the customer and may not be shared, redistributed,
sublicensed or transferred. The signing tooling lives in `tools/`.

## 5. Tech Stack & Dependencies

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
| Compliance | `AGENTRT_COMPLIANCE_STRICT` poisons banned functions (force-include) |

The build auto-detects the AgentRT header tree under `AGENTRT_ROOT`
(umbrella / management-repo / `agentrt-stubs/` layouts are all supported) and
reuses the runtime's POSIX feature-test macros and banned-functions
compliance header.

## 6. Installation & Usage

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
# 1. Clone (leaf repos live on the feature/official-hubs-01 branch)
git clone -b feature/official-hubs-01 git@atomgit.com:spharx/memoryrovol.git
cd memoryrovol

# 2. Point at the AgentRT runtime headers
export AGENTRT_ROOT=/path/to/OpenAirymax     # umbrella layout auto-detected

# 3. Configure (full L1-L4 build from source)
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
binary is delivered as a stripped, optionally obfuscated static library.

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
baseline that ships inside the runtime's built-in provider.

```bash
cmake -S . -B build -G Ninja -DMEMORYROVOL_OSS=ON -DBUILD_TESTS=ON
cmake --build build --parallel
```

### Integration into the AgentRT runtime

MemoryRovol is wired into the runtime by setting the `AGENTRT_WITH_MEMORYROVOL`
CMake option when building AgentRT itself:

```bash
# Inside the AgentRT runtime build
cmake -S agentrt -B build-agentrt \
    -DAGENTRT_WITH_MEMORYROVOL=ON \
    -DMemoryRovol_DIR=/opt/agentos/memoryrovol/lib/cmake/memoryrovol

cmake --build build-agentrt --parallel
```

At link time, the strong symbols in `memoryrovol_bridge_api.c` override the
weak symbols declared by the CoreLoopThree bridge, so all memory syscalls
are routed through MemoryRovol. The runtime then packages the linked binary
into the `products/docker` images and exposes it to `products/desktop`.

### Producing a precompiled commercial library

```bash
# Internal use — full pipeline: build → strip → (optional) OLLVM → package
./scripts/precompile.sh --ci --platform linux
# Artifacts written to scripts/artifacts/
```

### License provisioning

After obtaining a License Key from `license@spharx.cn`, place it at the path
the runtime searches (default `/etc/agentos/memoryrovol.lic`, overridable via
`agentrt_license_init()` or the `MEMORYROVOL_LICENSE_PATH` environment
variable). The constructor verifies the RSA-4096 signature offline and
populates the in-memory `agentrt_license_status_t` struct that gates L3/L4
feature flags at runtime.

## 7. Branch Strategy

- Leaf repository active development branch: **`feature/official-hubs-01`**
- Management repo (`products/`) tracks the same branch via git submodule
  pointer. Note that the submodule remote points at the `spharx`
  organization, not `openairymax`.

## 8. Related Repositories

| Repository | Link | Role |
|------------|------|------|
| Airymax Hub (umbrella) | [atomgit.com/openairymax/airymaxhub](https://atomgit.com/openairymax/airymaxhub) | Top-level management repo |
| Products (parent) | [atomgit.com/openairymax/products](https://atomgit.com/openairymax/products) | Packaging & distribution layer |
| AgentRT Runtime / SDK | `sdk/agentrt` (within hub) | Downstream runtime that links MemoryRovol |
| Desktop Client | [atomgit.com/openairymax/desktop](https://atomgit.com/openairymax/desktop) | Sibling leaf repo (open-source, AGPL/Apache) |
| Docker Deployment | [atomgit.com/openairymax/docker](https://atomgit.com/openairymax/docker) | Sibling leaf repo (open-source, AGPL/Apache) |
| **MemoryRovol (this repo)** | [atomgit.com/spharx/memoryrovol](https://atomgit.com/spharx/memoryrovol) | Commercial memory provider (SPHARX EULA) |

> **Organisation note**: `desktop` and `docker` live under `openairymax` and
> use the AGPL v3 + Apache 2.0 dual license. MemoryRovol is the sole leaf
> repository under the `spharx` organisation and the only one governed by a
> commercial EULA.

## 9. License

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

The full EULA text is in the [`LICENSE`](LICENSE) file. The build scripts
(`scripts/*.sh`) and `CMakeLists.txt` are themselves distributed under the
AGPL v3 + Apache 2.0 dual license (they are build tooling, not the licensed
Software); the precompiled library they produce remains closed-source
commercial.

For license inquiries, License Key issuance or technical support:

```
SPHARX Ltd.
Email: license@spharx.cn
Web:   https://spharx.cn/airymax/memoryrovol
```

Copyright (c) 2025-2026 **SPHARX Ltd.** All Rights Reserved.

*"From data intelligence emerges."*

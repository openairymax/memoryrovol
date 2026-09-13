<!-- SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 -->
<!-- Copyright (c) 2025-2026 SPHARX Ltd. All Rights Reserved. -->

# `.github/` — MemoryRovol 仓库自动化

> CI 工作流与 CODEOWNERS 配置，服务于
> [MemoryRovol](https://atomgit.com/openairymax/memoryrovol) 叶子仓库。

---

## 定位

MemoryRovol 是 Airymax AI Agent 运行时平台的**商业内存提供者**——
实现完整的 L1–L4 四层内存分层（L1 原始层 / L2 特征层 / L3 结构层 / L4 模式层），
以预编译 C 静态库形式通过弱符号桥接 API 链接到 AgentRT 运行时。
本目录承载该仓库的自动化配置（`.github/` 为通用约定目录）。

> ⚠️ **闭源商业产品。** MemoryRovol 不属于 AGPL v3 + Apache 2.0 双许可范围，
> 以 **SPHARX Commercial EULA v1.0** 独立分发；仓库托管于 AtomGit
> `openairymax` 组织下，仅用于分发与问题跟踪。

## 目录内容

```
.github/
├── README.md              # 本文件
├── CODEOWNERS             # 代码所有者（审查权限声明）
└── workflows/
    └── ci.yml             # 持续集成工作流
```

## 相关链接

| 资源 | 链接 |
|------|------|
| **主 README** | [memoryrovol/README.md](../README.md) |
| **中文 README** | [memoryrovol/README_zh.md](../README_zh.md) |
| **Products 管理仓** | [products/](https://atomgit.com/openairymax/products) |

## 许可证

MemoryRovol 受 **SPHARX Commercial EULA v1.0** 管辖
（SPDX: `LicenseRef-SPHARX-MemoryRovol-EULA-1.0`）。
详见仓库根目录 [LICENSE](../LICENSE) 与 [NOTICE](../NOTICE)。

Copyright (c) 2025-2026 SPHARX Ltd. All Rights Reserved.

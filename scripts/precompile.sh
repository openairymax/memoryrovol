#!/bin/bash
# ============================================================================
# MemoryRovol Precompile Pipeline (R-09-40)
#
# Copyright (c) 2026 SPHARX. All Rights Reserved.
# SPDX-FileCopyrightText: 2026 SPHARX.
# SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0
#
# 构建 MemoryRovol 预编译商业静态库（.a / .lib），用于外部客户交付。
#
# 流程:
#   1. 全量源码编译（L1+L2+L3+L4+Forgetting）为静态库
#   2. 去除调试符号（strip -s / strip /LTCG）
#   3. 混淆（可选，OLLVM 环境）
#   4. 打包发布（含头文件 + 库文件 + 版本清单）
#
# 用法:
#   ./precompile.sh [--ollvm] [--debug] [--platform linux|macos|windows]
#   ./precompile.sh --ci          # CI 模式：非交互，产物输出到 $HOME/.airymaxrt/prebuilt/memoryrovol（AIRY_PREBUILT_OUT 覆盖）
# ============================================================================

set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MR_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="${MR_ROOT}/../MemoryRovol-precompile-build"
# 产物目录默认源码区外（铁律 4.7）：发布流水线可直接引用；AIRY_PREBUILT_OUT 覆盖
ARTIFACTS_DIR="${AIRY_PREBUILT_OUT:-${HOME}/.airymaxrt/prebuilt/memoryrovol}"
TIMESTAMP="$(date +%Y%m%d-%H%M%S)"

USE_OLLVM=0
CI_MODE=0
TARGET_PLATFORM=""
DEBUG_BUILD=0

for arg in "$@"; do
    case "$arg" in
        --ollvm) USE_OLLVM=1 ;;
        --ci) CI_MODE=1 ;;
        --debug) DEBUG_BUILD=1 ;;
        --platform=*) TARGET_PLATFORM="${arg#*=}" ;;
        --help|-h)
            echo "MemoryRovol Precompile Pipeline"
            echo "Usage: $0 [--ollvm] [--ci] [--debug] [--platform=linux|macos|windows]"
            exit 0
            ;;
    esac
done

detect_platform() {
    if [[ -n "$TARGET_PLATFORM" ]]; then
        echo "$TARGET_PLATFORM"
        return
    fi
    case "$(uname -s)" in
        Linux*)  echo "linux" ;;
        Darwin*) echo "macos" ;;
        MINGW*|MSYS*|CYGWIN*) echo "windows" ;;
        *) echo "unknown" ;;
    esac
}

PLATFORM="$(detect_platform)"
LIB_EXT="a"
[[ "$PLATFORM" == "windows" ]] && LIB_EXT="lib"

echo "================================================================"
echo " MemoryRovol Precompile Pipeline"
echo " Platform: $PLATFORM"
echo " OLLVM:    $([[ $USE_OLLVM -eq 1 ]] && echo 'ON' || echo 'OFF')"
echo " Debug:    $([[ $DEBUG_BUILD -eq 1 ]] && echo 'ON' || echo 'OFF')"
echo " CI Mode:  $([[ $CI_MODE -eq 1 ]] && echo 'ON' || echo 'OFF')"
echo "================================================================"

check_dependencies() {
    local missing=()
    command -v cmake >/dev/null 2>&1 || missing+=("cmake")
    command -v make >/dev/null 2>&1 || missing+=("make")
    command -v strip >/dev/null 2>&1 || [[ "$PLATFORM" == "windows" ]] || missing+=("strip")
    command -v tar >/dev/null 2>&1 || missing+=("tar")

    if [[ $USE_OLLVM -eq 1 ]]; then
        if ! command -v clang >/dev/null 2>&1; then
            echo "WARNING: OLLVM requested but clang not found. Falling back to standard GCC."
            USE_OLLVM=0
        fi
    fi

    if [[ ${#missing[@]} -gt 0 ]]; then
        echo "ERROR: Missing dependencies: ${missing[*]}"
        exit 1
    fi
    echo "[OK] All dependencies satisfied"
}

setup_dirs() {
    rm -rf "$BUILD_DIR"
    mkdir -p "$BUILD_DIR"
    mkdir -p "$ARTIFACTS_DIR"
    echo "[OK] Build directory: $BUILD_DIR"
    echo "[OK] Artifacts directory: $ARTIFACTS_DIR"
}

configure_build() {
    local cmake_opts=(
        "-DCMAKE_BUILD_TYPE=$([[ $DEBUG_BUILD -eq 1 ]] && echo 'Debug' || echo 'Release')"
        "-DMEMORYROVOL_OSS=OFF"
        "-DBUILD_TESTS=OFF"
        "-DCMAKE_POSITION_INDEPENDENT_CODE=ON"
    )

    if [[ $USE_OLLVM -eq 1 ]]; then
        cmake_opts+=(
            "-DCMAKE_C_COMPILER=clang"
            "-DCMAKE_CXX_COMPILER=clang++"
            "-DCMAKE_C_FLAGS=-mllvm -fla -mllvm -sub -mllvm -bcf -mllvm -split"
        )
    fi

    if [[ "$PLATFORM" == "macos" ]]; then
        cmake_opts+=("-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64")
    fi

    echo "[INFO] Configuring with: cmake ${cmake_opts[*]} $MR_ROOT"
    cd "$BUILD_DIR"
    cmake "${cmake_opts[@]}" "$MR_ROOT"
    echo "[OK] CMake configuration complete"
}

build_library() {
    local nproc_value
    nproc_value=$(nproc 2>/dev/null || sysctl -n hw.logicalcpu 2>/dev/null || echo 4)

    echo "[INFO] Building with $nproc_value parallel jobs..."
    cmake --build . --config "$([[ $DEBUG_BUILD -eq 1 ]] && echo 'Debug' || echo 'Release')" \
        -j"$nproc_value" 2>&1 | tail -20

    if [[ ${PIPESTATUS[0]} -ne 0 ]]; then
        echo "ERROR: Build failed!"
        exit 2
    fi
    echo "[OK] Build complete"
}

find_output_lib() {
    local lib_path
    lib_path=$(find "$BUILD_DIR" -name "libmemoryrovol*.${LIB_EXT}" \
               -o -name "libagentrt_memoryrovol*.${LIB_EXT}" \
               2>/dev/null | head -1)
    if [[ -z "$lib_path" ]]; then
        echo "ERROR: Cannot find output static library!"
        echo "Searching in: $BUILD_DIR"
        find "$BUILD_DIR" -name "*.${LIB_EXT}" 2>/dev/null || true
        exit 3
    fi
    echo "$lib_path"
}

strip_symbols() {
    local lib_path="$1"
    local stripped_path="${ARTIFACTS_DIR}/libmemoryrovol_pro.${LIB_EXT}"

    cp "$lib_path" "$stripped_path"

    if [[ "$PLATFORM" == "windows" ]]; then
        echo "[INFO] Windows: skipping strip (use /LTCG in MSVC)"
    else
        echo "[INFO] Stripping symbols from $stripped_path..."
        local before_size
        before_size=$(stat -c%s "$stripped_path" 2>/dev/null || stat -f%z "$stripped_path" 2>/dev/null || echo 0)
        strip -s "$stripped_path" 2>/dev/null || strip "$stripped_path" 2>/dev/null || true
        local after_size
        after_size=$(stat -c%s "$stripped_path" 2>/dev/null || stat -f%z "$stripped_path" 2>/dev/null || echo 0)
        echo "[OK] Stripped: ${before_size} → ${after_size} bytes ($(( (before_size - after_size) * 100 / before_size ))% reduced)"
    fi

    # 兼容 install.sh/package-full-release.sh 期望的归档名（AgentRT target
    # agentrt_memoryrovol → libagentrt_memoryrovol.a；CMake 以
    # -DMEMORYROVOL_PRO_LIB=${MODULES_DIR}/memoryrovol/libagentrt_memoryrovol.a
    # 注入）。两份同名副本，保证两套集成路径都可找到。
    cp "$stripped_path" "${ARTIFACTS_DIR}/libagentrt_memoryrovol.${LIB_EXT}"

    echo "$stripped_path"
}

verify_library() {
    local lib_path="$1"

    echo "[INFO] Verifying library: $lib_path"

    if [[ ! -f "$lib_path" ]]; then
        echo "ERROR: Library file not found: $lib_path"
        exit 4
    fi

    local lib_size
    lib_size=$(stat -c%s "$lib_path" 2>/dev/null || stat -f%z "$lib_path" 2>/dev/null || echo 0)
    if [[ "$lib_size" -lt 1024 ]]; then
        echo "ERROR: Library too small ($lib_size bytes)"
        exit 5
    fi

    if [[ "$PLATFORM" != "windows" ]]; then
        echo "[INFO] Exported symbols:"
        nm "$lib_path" 2>/dev/null | grep ' T ' | head -20 || echo "[WARN] nm failed (expected after strip)"
    fi

    echo "[OK] Library verification passed ($lib_size bytes)"
}

collect_headers() {
    local headers_dir="${ARTIFACTS_DIR}/include/memoryrovol"
    mkdir -p "$headers_dir"

    echo "[INFO] Collecting header files..."
    find "$MR_ROOT/include" -name "*.h" -exec cp {} "$headers_dir/" \;

    local header_count
    header_count=$(find "$headers_dir" -name "*.h" | wc -l)
    echo "[OK] Collected $header_count header files"
}

generate_manifest() {
    local manifest="${ARTIFACTS_DIR}/MANIFEST.txt"
    local version
    version=$(grep 'project(agentrt-memoryrovol' "$MR_ROOT/CMakeLists.txt" | \
              sed 's/.*VERSION \([0-9.]*\).*/\1/' || echo "unknown")

    cat > "$manifest" <<EOF
MemoryRovol Precompiled Commercial Library
===========================================
Version:    ${version}
Platform:   ${PLATFORM}
Build Date: $(date -u +"%Y-%m-%dT%H:%M:%SZ")
OLLVM:      $([[ $USE_OLLVM -eq 1 ]] && echo 'YES' || echo 'NO')
Debug:      $([[ $DEBUG_BUILD -eq 1 ]] && echo 'YES' || echo 'NO')

Files:
  libmemoryrovol_pro.${LIB_EXT}   — Precompiled static library (L1+L2+L3+L4+Forgetting)
  include/memoryrovol/*.h         — Public API headers

Integration:
  AgentRT:   cmake -DMEMORYROVOL_PRO_LIB=/path/to/libmemoryrovol_pro.${LIB_EXT}
  Standalone: gcc your_app.c -Iinclude -L. -lmemoryrovol_pro

License:
  This library requires a valid license file to operate.
  Contact sales@spharx.cn for licensing.

SHA256:
  $(sha256sum "${ARTIFACTS_DIR}/libmemoryrovol_pro.${LIB_EXT}" 2>/dev/null || echo "  N/A")
EOF

    echo "[OK] Manifest generated: $manifest"
}

package_artifact() {
    local pkg_name="memoryrovol-pro-${PLATFORM}-${TIMESTAMP}.tar.gz"
    local pkg_path="${ARTIFACTS_DIR}/${pkg_name}"

    echo "[INFO] Packaging artifact: $pkg_name"
    cd "$ARTIFACTS_DIR"
    tar -czf "$pkg_path" \
        "libmemoryrovol_pro.${LIB_EXT}" \
        "libagentrt_memoryrovol.${LIB_EXT}" \
        include/ \
        MANIFEST.txt

    local pkg_size
    pkg_size=$(stat -c%s "$pkg_path" 2>/dev/null || stat -f%z "$pkg_path" 2>/dev/null || echo 0)
    echo "[OK] Package created: $pkg_path ($pkg_size bytes)"
    echo "$pkg_path"
}

print_summary() {
    local pkg_path="$1"
    echo ""
    echo "================================================================"
    echo " PRE-COMPILE PIPELINE COMPLETE"
    echo "================================================================"
    echo " Platform:  $PLATFORM"
    echo " Artifacts: $ARTIFACTS_DIR"
    echo " Package:   $pkg_path"
    echo " Contents:"
    ls -la "$ARTIFACTS_DIR/"
    echo "================================================================"
}

main() {
    check_dependencies
    setup_dirs
    configure_build
    build_library
    local raw_lib
    raw_lib=$(find_output_lib)
    echo "[INFO] Raw library: $raw_lib"
    local stripped_lib
    stripped_lib=$(strip_symbols "$raw_lib")
    verify_library "$stripped_lib"
    collect_headers
    generate_manifest
    local final_pkg
    final_pkg=$(package_artifact)
    print_summary "$final_pkg"
}

main

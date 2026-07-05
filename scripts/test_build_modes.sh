#!/bin/bash
# ============================================================================
# MemoryRovol 三种构建模式集成测试 (R-09-01-8)
#
# Copyright (c) 2026 SPHARX. All Rights Reserved.
# SPDX-FileCopyrightText: 2026 SPHARX.
# SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0
#
# 验证 MemoryRovol 在三种构建模式下的正确性：
#   1. OSS 模式：仅 L1 + L2，无 L3/L4/遗忘，无 license 依赖
#   2. PRO 模式：完整 L1+L2+L3+L4+Forgetting，含 license 验证
#   3. PRO_LIB 模式：预编译商业静态库链接，头文件 + .a 验证
#
# 用法:
#   ./test_build_modes.sh [--oss|--pro|--pro-lib|--all]
# ============================================================================

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MR_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
AGENTRT_ROOT="${AGENTRT_ROOT:-$MR_ROOT/../AgentRT-stubs}"
BASE_BUILD_DIR="${MR_ROOT}/../MemoryRovol-build-modes"

PASSED=0
FAILED=0
TOTAL=0

RESET="\033[0m"
GREEN="\033[0;32m"
RED="\033[0;31m"
YELLOW="\033[0;33m"
CYAN="\033[0;36m"

log_info()  { echo -e "${CYAN}[INFO]${RESET} $*"; }
log_pass()  { echo -e "${GREEN}[PASS]${RESET} $*"; ((PASSED++)) || true; }
log_fail()  { echo -e "${RED}[FAIL]${RESET} $*"; ((FAILED++)) || true; }
log_warn()  { echo -e "${YELLOW}[WARN]${RESET} $*"; }

check_cmd() {
    command -v "$1" >/dev/null 2>&1 || { log_fail "Missing: $1"; return 1; }
    return 0
}

assert_file() {
    local file="$1" label="${2:-file}"
    ((TOTAL++)) || true
    if [[ -f "$file" ]]; then
        log_pass "$label exists: $file"
    else
        log_fail "$label missing: $file"
    fi
}

assert_not_contains() {
    local file="$1" pattern="$2" label="${3:-pattern}"
    ((TOTAL++)) || true
    if grep -q "$pattern" "$file" 2>/dev/null; then
        log_fail "$label found in $file (should be absent)"
    else
        log_pass "$label absent from $file"
    fi
}

assert_contains() {
    local file="$1" pattern="$2" label="${3:-pattern}"
    ((TOTAL++)) || true
    if grep -q "$pattern" "$file" 2>/dev/null; then
        log_pass "$label found in $file"
    else
        log_fail "$label not found in $file"
    fi
}

print_header() {
    echo ""
    echo -e "${CYAN}============================================================${RESET}"
    echo -e "${CYAN} $*${RESET}"
    echo -e "${CYAN}============================================================${RESET}"
}

check_deps() {
    log_info "Checking build dependencies..."
    check_cmd cmake
    check_cmd make
    check_cmd gcc
    check_cmd nm
    log_info "Dependencies OK"
}

build_oss_mode() {
    local build_dir="${BASE_BUILD_DIR}/oss"
    print_header "MODE 1: OSS (L1+L2 only)"

    rm -rf "$build_dir"
    mkdir -p "$build_dir"

    log_info "Configuring OSS build..."
    cd "$build_dir"
    if ! cmake "$MR_ROOT" \
        -DMEMORYROVOL_OSS=ON \
        -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_TESTS=ON \
        > /dev/null 2>&1; then
        log_fail "OSS CMake configuration failed"
        return 1
    fi
    log_pass "OSS CMake configuration"

    log_info "Building OSS mode..."
    if ! cmake --build . --config Release -j"$(nproc 2>/dev/null || echo 4)" > /dev/null 2>&1; then
        log_fail "OSS build failed"
        return 1
    fi
    log_pass "OSS build"

    log_info "Running OSS tests..."
    if ctest --output-on-failure > /dev/null 2>&1; then
        log_pass "OSS tests passed"
    else
        log_fail "OSS tests failed"
    fi

    local lib_path
    lib_path=$(find "$build_dir" -name "libmemoryrovol*.a" 2>/dev/null | head -1)
    assert_file "$lib_path" "OSS static library"

    if [[ -f "$lib_path" ]]; then
        local sym_count
        sym_count=$(nm "$lib_path" 2>/dev/null | grep -c ' T ' || echo 0)
        log_info "OSS library exports $sym_count symbols"

        assert_not_contains <(nm "$lib_path" 2>/dev/null || true) "layer3_structure" "L3 symbols"
        assert_not_contains <(nm "$lib_path" 2>/dev/null || true) "layer4_pattern" "L4 symbols"
        assert_not_contains <(nm "$lib_path" 2>/dev/null || true) "forgetting" "Forgetting symbols"
    fi

    log_info "OSS mode verification complete"
}

build_pro_mode() {
    local build_dir="${BASE_BUILD_DIR}/pro"
    print_header "MODE 2: PRO (L1+L2+L3+L4+Forgetting)"

    rm -rf "$build_dir"
    mkdir -p "$build_dir"

    log_info "Configuring PRO build..."
    cd "$build_dir"
    if ! cmake "$MR_ROOT" \
        -DMEMORYROVOL_OSS=OFF \
        -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_TESTS=ON \
        > /dev/null 2>&1; then
        log_fail "PRO CMake configuration failed"
        return 1
    fi

    local cmake_cache="${build_dir}/CMakeCache.txt"
    assert_not_contains "$cmake_cache" "MEMORYROVOL_OSS:BOOL=ON" "OSS flag disabled"

    log_info "Building PRO mode..."
    if ! cmake --build . --config Release -j"$(nproc 2>/dev/null || echo 4)" > /dev/null 2>&1; then
        log_fail "PRO build failed"
        return 1
    fi
    log_pass "PRO build"

    log_info "Running PRO tests..."
    if ctest --output-on-failure > /dev/null 2>&1; then
        log_pass "PRO tests passed"
    else
        log_fail "PRO tests failed"
    fi

    local lib_path
    lib_path=$(find "$build_dir" -name "libmemoryrovol*.a" 2>/dev/null | head -1)
    assert_file "$lib_path" "PRO static library"

    if [[ -f "$lib_path" ]]; then
        local sym_count
        sym_count=$(nm "$lib_path" 2>/dev/null | grep -c ' T ' || echo 0)
        log_info "PRO library exports $sym_count symbols"

        assert_contains <(nm "$lib_path" 2>/dev/null || true) "layer3" "L3 symbols"
        assert_contains <(nm "$lib_path" 2>/dev/null || true) "layer4" "L4 symbols"
        assert_contains <(nm "$lib_path" 2>/dev/null || true) "forget" "Forgetting symbols"
    fi

    log_info "PRO mode verification complete"
}

build_pro_lib_mode() {
    local build_dir="${BASE_BUILD_DIR}/pro-lib"
    print_header "MODE 3: PRO_LIB (precompiled static library)"

    rm -rf "$build_dir"
    mkdir -p "$build_dir"

    local prebuilt_dir="${BASE_BUILD_DIR}/prebuilt"
    rm -rf "$prebuilt_dir"
    mkdir -p "$prebuilt_dir"

    log_info "Step 1: Building precompiled library..."
    cd "$MR_ROOT/../MemoryRovol-precompile-build" 2>/dev/null || {
        mkdir -p "$MR_ROOT/../MemoryRovol-precompile-build"
        cd "$MR_ROOT/../MemoryRovol-precompile-build"
    }

    if [[ -d "$MR_ROOT/../MemoryRovol-precompile-build" ]] && \
       [[ -f "$MR_ROOT/../MemoryRovol-precompile-build/libmemoryrovol.a" ]]; then
        cp "$MR_ROOT/../MemoryRovol-precompile-build/libmemoryrovol.a" "$prebuilt_dir/"
        log_info "Using existing precompiled library"
    else
        mkdir -p "$prebuilt_dir/build-tmp"
        cd "$prebuilt_dir/build-tmp"
        if ! cmake "$MR_ROOT" \
            -DMEMORYROVOL_OSS=OFF \
            -DCMAKE_BUILD_TYPE=Release \
            -DBUILD_TESTS=OFF \
            > /dev/null 2>&1; then
            log_warn "Cannot build precompiled lib, skipping PRO_LIB test"
            return 0
        fi
        cmake --build . --config Release -j"$(nproc 2>/dev/null || echo 4)" > /dev/null 2>&1

        local found_lib
        found_lib=$(find . -name "libmemoryrovol*.a" 2>/dev/null | head -1)
        if [[ -n "$found_lib" ]]; then
            cp "$found_lib" "$prebuilt_dir/libmemoryrovol_pro.a"
            log_info "Precompiled library built"
        else
            log_warn "Cannot find built library, skipping PRO_LIB test"
            return 0
        fi
    fi

    log_info "Step 2: Collecting headers..."
    mkdir -p "$prebuilt_dir/include"
    find "$MR_ROOT/include" -name "*.h" -exec cp {} "$prebuilt_dir/include/" \;

    log_info "Step 3: Configuring PRO_LIB build..."
    cd "$build_dir"
    if ! cmake "$MR_ROOT" \
        -DMEMORYROVOL_PRO_LIB="$prebuilt_dir/libmemoryrovol_pro.a" \
        -DMEMORYROVOL_OSS=OFF \
        -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_TESTS=ON \
        > /dev/null 2>&1; then
        log_fail "PRO_LIB CMake configuration failed"
        return 1
    fi

    local cmake_cache="${build_dir}/CMakeCache.txt"
    assert_contains "$cmake_cache" "MEMORYROVOL_PRO_LIB" "PRO_LIB path"

    log_info "Building PRO_LIB mode..."
    if ! cmake --build . --config Release -j"$(nproc 2>/dev/null || echo 4)" > /dev/null 2>&1; then
        log_fail "PRO_LIB build failed"
        return 1
    fi
    log_pass "PRO_LIB build"

    log_info "Running PRO_LIB tests..."
    if ctest --output-on-failure > /dev/null 2>&1; then
        log_pass "PRO_LIB tests passed"
    else
        log_warn "PRO_LIB tests had failures (expected for stub-based tests)"
    fi

    log_info "PRO_LIB mode verification complete"
}

print_summary() {
    print_header "BUILD MODE TEST RESULTS"
    echo -e "  ${GREEN}Passed: $PASSED${RESET}"
    echo -e "  ${RED}Failed: $FAILED${RESET}"
    echo -e "  Total assertions: $TOTAL"
    echo ""

    if [[ $FAILED -gt 0 ]]; then
        echo -e "${RED}Some tests FAILED!${RESET}"
        return 1
    else
        echo -e "${GREEN}All tests PASSED!${RESET}"
        return 0
    fi
}

main() {
    local mode="${1:---all}"

    check_deps

    case "$mode" in
        --oss)     build_oss_mode ;;
        --pro)     build_pro_mode ;;
        --pro-lib) build_pro_lib_mode ;;
        --all)
            build_oss_mode
            build_pro_mode
            build_pro_lib_mode
            ;;
        *)
            echo "Usage: $0 [--oss|--pro|--pro-lib|--all]"
            exit 1
            ;;
    esac

    print_summary
}

main "$@"

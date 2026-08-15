# Copyright (c) 2026 SPHARX. All Rights Reserved. "From data intelligence emerges."
# MemoryRovol 模块顶层构建文件
# 
# 注意：本文件中的宏定义与顶层 agentos/atoms/CMakeLists.txt 保持一致，
#       统一使用 AIRY_HAS_* 前缀

cmake_minimum_required(VERSION 3.20)
project(agentos-memoryrovol VERSION 0.1.2 LANGUAGES C)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR
        "MemoryRovol in-source builds are not allowed!\n"
        "Please use an out-of-source build directory:\n"
        "  mkdir -p ../MemoryRovol-build && cd ../MemoryRovol-build\n"
        "  cmake ../MemoryRovol\n"
    )
endif()

# 选项
option(BUILD_SHARED_LIBS "Build shared libraries instead of static libraries" OFF)
option(BUILD_TESTS "Build unit tests" ON)
option(ENABLE_TRACING "Enable OpenTelemetry tracing" OFF)
option(USE_SENTENCE_TRANSFORMERS "Enable Sentence Transformers support" OFF)
option(MEMORYROVOL_OSS "Build open-source edition (L1+L2 only, no L3/L4/forgetting)" OFF)
option(MEMORYROVOL_FULL_LOCAL "Local development mode: enable all features without a license file (source PRO builds only)" OFF)
option(WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(AIRY_COMPLIANCE_STRICT "Enable strict compliance mode (poison unsafe functions)" ON)

# MEMORYROVOL_PRO_LIB: path to precompiled commercial static library (.a/.lib)
# When set, links against the precompiled PRO library instead of compiling from source
if(DEFINED MEMORYROVOL_PRO_LIB)
    if(MEMORYROVOL_OSS)
        message(FATAL_ERROR
            "MEMORYROVOL_OSS and MEMORYROVOL_PRO_LIB are mutually exclusive.\n"
            "OSS mode builds only L1+L2 from source; PRO_LIB mode links a precompiled\n"
            "commercial library with full L1-L4+forgetting support.\n"
            "Set only one of these options."
        )
    endif()
    if(NOT EXISTS "${MEMORYROVOL_PRO_LIB}")
        message(FATAL_ERROR
            "MEMORYROVOL_PRO_LIB specified but file not found: ${MEMORYROVOL_PRO_LIB}\n"
            "Please provide a valid path to the precompiled MemoryRovol PRO library."
        )
    endif()
    message(STATUS "MemoryRovol PRO mode: linking precompiled library ${MEMORYROVOL_PRO_LIB}")
    set(MEMORYROVOL_PRO_MODE ON)
else()
    set(MEMORYROVOL_PRO_MODE OFF)
endif()

if(MEMORYROVOL_OSS)
    message(STATUS "MemoryRovol OSS mode: building L1+L2 only (no L3/L4/forgetting)")
elseif(NOT MEMORYROVOL_PRO_MODE)
    message(STATUS "MemoryRovol PRO mode: building full L1+L2+L3+L4+forgetting from source")
endif()

# FULL_LOCAL 仅在源码 PRO 构建下有意义（OSS 无 L3/L4 代码，PRO_LIB 走预编译库）
if(MEMORYROVOL_FULL_LOCAL)
    if(MEMORYROVOL_OSS)
        message(FATAL_ERROR
            "MEMORYROVOL_FULL_LOCAL and MEMORYROVOL_OSS are mutually exclusive.\n"
            "FULL_LOCAL unlocks all features in source builds; OSS builds only L1+L2.\n"
            "Set only one of these options."
        )
    elseif(MEMORYROVOL_PRO_MODE)
        message(FATAL_ERROR
            "MEMORYROVOL_FULL_LOCAL cannot be used with MEMORYROVOL_PRO_LIB.\n"
            "FULL_LOCAL applies to source builds; PRO_LIB links a precompiled library\n"
            "whose license policy is fixed at build time of the prebuilt artifact."
        )
    endif()
    message(STATUS "MemoryRovol FULL_LOCAL mode: all features enabled without license file (local development)")
endif()

if(AGENTRT_ROOT)
    message(STATUS "AGENTRT_ROOT set: ${AGENTRT_ROOT} (standalone build mode)")
    get_filename_component(AGENTRT_ROOT_ABS "${AGENTRT_ROOT}" ABSOLUTE)
    # AGENTRT_ROOT 可能指向两种路径：
    #   (a) 伞仓根目录（OpenAirymax/）：bridge 设置的 AGENTRT_ROOT 为此模式
    #       此时主代码子目录为 agentrt/agentrt/（两层 agentrt）
    #   (b) agentrt 管理仓根目录（OpenAirymax/agentrt/）：
    #       此时主代码子目录为 agentrt/（一层 agentrt）
    # 同时支持 agentrt-stubs/（独立 stub 目录）布局。
    if(EXISTS "${AGENTRT_ROOT_ABS}/agentrt-stubs/agentrt")
        set(AGENTRT_INCLUDE_DIR "${AGENTRT_ROOT_ABS}/agentrt-stubs/agentrt")
        set(AGENTRT_ATOMS_DIR "${AGENTRT_ROOT_ABS}/agentrt-stubs/agentrt/atoms")
        set(_AGENTRT_STUBS_MODE ON)
    elseif(EXISTS "${AGENTRT_ROOT_ABS}/agentrt/agentrt")
        # (a) AGENTRT_ROOT = 伞仓根目录（OpenAirymax/）
        set(AGENTRT_INCLUDE_DIR "${AGENTRT_ROOT_ABS}/agentrt/agentrt")
        set(AGENTRT_ATOMS_DIR "${AGENTRT_ROOT_ABS}/agentrt/agentrt/atoms")
        set(_AGENTRT_STUBS_MODE OFF)
    elseif(EXISTS "${AGENTRT_ROOT_ABS}/agentrt")
        # (b) AGENTRT_ROOT = agentrt 管理仓根目录（OpenAirymax/agentrt/）
        set(AGENTRT_INCLUDE_DIR "${AGENTRT_ROOT_ABS}/agentrt")
        set(AGENTRT_ATOMS_DIR "${AGENTRT_ROOT_ABS}/agentrt/atoms")
        set(_AGENTRT_STUBS_MODE OFF)
    else()
        message(WARNING "Neither agentrt-stubs/ nor agentrt/ found under AGENTRT_ROOT=${AGENTRT_ROOT_ABS}")
        set(AGENTRT_INCLUDE_DIR "${AGENTRT_ROOT_ABS}/agentrt/agentrt")
        set(AGENTRT_ATOMS_DIR "${AGENTRT_ROOT_ABS}/agentrt/agentrt/atoms")
        set(_AGENTRT_STUBS_MODE OFF)
    endif()
else()
    message(STATUS "AGENTRT_ROOT not set (embedded build mode, assuming part of AgentRT tree)")
    # 支持 agentrt-stubs/ 和 agentrt/ 两种布局
    # 注意：从 products/memoryrovol/ 到 agentrt 管理仓的 agentrt/ 子目录，
    # 需要向上 2 级（../../）进入 OpenAirymax/，再进入 agentrt/agentrt/。
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt-stubs/agentrt")
        set(AGENTRT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt-stubs/agentrt")
        set(AGENTRT_ATOMS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt-stubs/agentrt/atoms")
        set(_AGENTRT_STUBS_MODE ON)
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt/agentrt")
        set(AGENTRT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt/agentrt")
        set(AGENTRT_ATOMS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt/agentrt/atoms")
        set(_AGENTRT_STUBS_MODE OFF)
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt/commons")
        # 一层布局：管理仓根（airymaxhub/agentrt/），agentrt 主代码直接在其下
        # （agentrt/commons、agentrt/daemons …），区别于上面的两层 agentrt/agentrt/
        set(AGENTRT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt")
        set(AGENTRT_ATOMS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt/atoms")
        set(_AGENTRT_STUBS_MODE OFF)
    else()
        message(WARNING "Neither agentrt-stubs/ nor agentrt/agentrt/ nor agentrt/ found as sibling directory")
        set(AGENTRT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt")
        set(AGENTRT_ATOMS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../agentrt/atoms")
        set(_AGENTRT_STUBS_MODE OFF)
    endif()
endif()

# POSIX feature test macros (consistent with AgentRT CMakeLists)
if(UNIX AND NOT APPLE)
    add_compile_definitions(
        _POSIX_C_SOURCE=200809L
        _XOPEN_SOURCE=700
        _GNU_SOURCE
    )
    message(STATUS "POSIX feature test macros enabled for Linux")
elseif(APPLE)
    add_compile_definitions(
        _POSIX_C_SOURCE=200112L
        _DARWIN_C_SOURCE
    )
    message(STATUS "POSIX feature test macros enabled for macOS")
endif()

# SE-01: Banned functions compliance injection (consistent with AgentRT CMakeLists)
if(NOT MSVC)
    # 嵌入式构建（由 agentrt/atoms/memoryrovol bridge 引入，MEMORYROVOL_EMBEDDED=ON）
    # 时，agentrt 顶层 CMakeLists 已通过 add_compile_options 注入同一
    # banned_functions.h（目录属性传递到子目录）。此处重复注入会触发 CMake
    # flag 去重：后者的 "-include" 前缀被吞掉，banned_functions.h 变成裸路径
    # 被 gcc 当作第二个输入文件，导致
    # "cannot specify '-o' with '-c' with multiple files" 编译失败（IRON-8）。
    # 独立构建（cmake 直接配置本仓库）时 AGENTRT 顶层未注入，仍需此处注入。
    if(AIRY_COMPLIANCE_STRICT AND NOT MEMORYROVOL_EMBEDDED)
        add_compile_options("-include" "${AGENTRT_INCLUDE_DIR}/commons/utils/compliance/include/banned_functions.h")
    endif()
endif()

# 查找依赖
find_package(PkgConfig QUIET)
find_package(OpenSSL QUIET)
find_package(Threads REQUIRED)

# 查找 FAISS（与顶层 CMakeLists.txt 保持一致的宏命名）
if(PkgConfig_FOUND)
    pkg_check_modules(FAISS QUIET faiss)
    if(FAISS_FOUND)
        message(STATUS "FAISS found: ${FAISS_VERSION}")
        add_compile_definitions(AIRY_HAS_FAISS=1)
    else()
        message(WARNING "FAISS not found, some vector search features may be limited")
    endif()
else()
    message(WARNING "PkgConfig not found, cannot check for FAISS")
endif()

# 查找 libcurl（与顶层 CMakeLists.txt 保持一致的宏命名）
if(PkgConfig_FOUND)
    pkg_check_modules(LIBCURL QUIET libcurl)
    if(LIBCURL_FOUND)
        message(STATUS "libcurl found: ${LIBCURL_VERSION}")
        add_compile_definitions(AIRY_HAS_CURL=1)
    else()
        message(WARNING "libcurl not found, network features may be limited")
    endif()
else()
    message(WARNING "PkgConfig not found, cannot check for libcurl")
endif()

# 查找 cJSON（与顶层 CMakeLists.txt 保持一致的宏命名）
if(PkgConfig_FOUND)
    pkg_check_modules(CJSON QUIET libcjson)
    if(CJSON_FOUND)
        message(STATUS "cJSON found: ${CJSON_VERSION}")
        add_compile_definitions(AIRY_HAS_CJSON=1)
    else()
        message(WARNING "cJSON not found, JSON features may be limited")
    endif()
else()
    message(WARNING "PkgConfig not found, cannot check for cJSON")
endif()

# 查找 libyaml（与顶层 CMakeLists.txt 保持一致的宏命名）
if(PkgConfig_FOUND)
    pkg_check_modules(YAML QUIET yaml-0.1)
    if(YAML_FOUND)
        message(STATUS "libyaml found: ${YAML_VERSION}")
        add_compile_definitions(AIRY_HAS_YAML=1)
    else()
        message(WARNING "libyaml not found, YAML features may be limited")
    endif()
else()
    message(WARNING "PkgConfig not found, cannot check for libyaml")
endif()

# 查找 SQLite3（与顶层 CMakeLists.txt 保持一致的宏命名）
if(PkgConfig_FOUND)
    pkg_check_modules(SQLITE3 QUIET sqlite3)
    if(SQLITE3_FOUND)
        message(STATUS "SQLite3 found: ${SQLITE3_VERSION}")
        add_compile_definitions(AIRY_HAS_SQLITE3=1)
    else()
        message(WARNING "SQLite3 not found, storage features may be limited")
    endif()
else()
    message(WARNING "PkgConfig not found, cannot check for SQLite3")
endif()

# 查找 libzstd（L1 增强存储 advanced_storage 系列的压缩引擎依赖）
if(PkgConfig_FOUND)
    pkg_check_modules(ZSTD QUIET libzstd)
    if(ZSTD_FOUND)
        message(STATUS "libzstd found: ${ZSTD_VERSION}")
        add_compile_definitions(AIRY_HAS_ZSTD=1)
    else()
        message(WARNING "libzstd not found, advanced_storage compression features will be disabled")
    endif()
else()
    message(WARNING "PkgConfig not found, cannot check for libzstd")
endif()

# 可选：Sentence Transformers
if(USE_SENTENCE_TRANSFORMERS AND PkgConfig_FOUND)
    pkg_check_modules(SENTENCE_TRANSFORMERS sentence_transformers)
    if(SENTENCE_TRANSFORMERS_FOUND)
        add_compile_definitions(AIRY_HAS_SENTENCE_TRANSFORMERS=1)
    else()
        message(WARNING "Sentence Transformers not found, disabling support")
    endif()
endif()

# CPack packaging configuration
set(CPACK_PACKAGE_NAME "agentos-memoryrovol")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_VENDOR "SPHARX")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "AgentRT MemoryRovol - Multi-layer memory system")
set(CPACK_PACKAGE_DESCRIPTION "MemoryRovol provides a 4-layer memory architecture (L1 Raw, L2 Feature, L3 Structure, L4 Pattern) with forgetting, retrieval, and commercial licensing support for AgentRT.")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/spharx/agentos-memoryrovol")
set(CPACK_PACKAGE_CONTACT "agentos@spharx.com")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")

set(CPACK_PACKAGE_INSTALL_DIRECTORY "agentos/memoryrovol")

if(MEMORYROVOL_OSS)
    set(CPACK_PACKAGE_NAME "agentos-memoryrovol-oss")
    set(CPACK_DEBIAN_PACKAGE_NAME "agentos-memoryrovol-oss")
    set(CPACK_RPM_PACKAGE_NAME "agentos-memoryrovol-oss")
else()
    set(CPACK_DEBIAN_PACKAGE_NAME "agentos-memoryrovol")
    set(CPACK_RPM_PACKAGE_NAME "agentos-memoryrovol")
endif()

set(CPACK_DEBIAN_PACKAGE_DEPENDS "libc6 (>= 2.31), libcurl4 (>= 7.68), libcjson1 (>= 1.7)")
set(CPACK_DEBIAN_PACKAGE_SECTION "libs")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "SPHARX <agentos@spharx.com>")

set(CPACK_RPM_PACKAGE_LICENSE "Proprietary")
set(CPACK_RPM_PACKAGE_GROUP "System Environment/Libraries")
set(CPACK_RPM_PACKAGE_REQUIRES "libcurl >= 7.68, cjson >= 1.7")

set(CPACK_SOURCE_GENERATOR "TGZ")
set(CPACK_SOURCE_IGNORE_FILES
    "/build/"
    "/build_*/"
    "/\\.git/"
    "/\\.vscode/"
    "\\.o$"
    "\\.a$"
    "\\.so$"
    "~$"
)

include(CPack)

# 包含子目录
add_subdirectory(src)

if(NOT MEMORYROVOL_OSS AND NOT MEMORYROVOL_PRO_MODE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools")
    add_subdirectory(tools)
endif()

# 安全编译选项（基于AgentRT C编码风格指南附录A）
if(BUILD_TESTS AND TARGET agentrt_memoryrovol)
    get_target_property(_mr_imported_test agentrt_memoryrovol IMPORTED)
    if(NOT _mr_imported_test)
        target_compile_definitions(agentrt_memoryrovol PRIVATE MEMORYROVOL_TESTING)
    endif()
endif()

if(TARGET agentrt_memoryrovol)
    # 检查是否为 IMPORTED 目标（PRO 模式使用预编译库）
    get_target_property(_mr_imported agentrt_memoryrovol IMPORTED)
    if(NOT _mr_imported)
        # 仅对非 IMPORTED 目标设置编译/链接选项
        if(MSVC)
            target_compile_options(agentrt_memoryrovol PRIVATE /W4 /WX)
            target_compile_definitions(agentrt_memoryrovol PRIVATE _CRT_SECURE_NO_WARNINGS)
            # MSVC安全选项
            target_compile_options(agentrt_memoryrovol PRIVATE /GS)  # 缓冲区安全检查
            target_compile_options(agentrt_memoryrovol PRIVATE /sdl) # 启用额外安全检查
            target_compile_options(agentrt_memoryrovol PRIVATE /guard:cf) # 控制流防护
        else()
            target_compile_options(agentrt_memoryrovol PRIVATE -Wall -Wextra -Wpedantic -Wno-stringop-truncation -Wno-format-truncation)
            if(WARNINGS_AS_ERRORS)
                target_compile_options(agentrt_memoryrovol PRIVATE -Werror=all -Werror=extra)
            endif()
            # GCC/Clang安全选项
            target_compile_options(agentrt_memoryrovol PRIVATE -fstack-protector-strong)
            # _FORTIFY_SOURCE=2 需要 -O1 或更高优化级别：Debug/空构建类型下
            # 跳过（与 agentrt 顶层 compilerflags.cmake 一致），否则编译期触发
            # "_FORTIFY_SOURCE requires compiling with optimization (-O)" 警告；
            # Apple 平台的 fortify 支持依赖 macOS 11+ SDK，保守跳过避免
            # 部署目标相关的头文件兼容问题。
            if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT CMAKE_BUILD_TYPE STREQUAL "" AND NOT APPLE)
                target_compile_definitions(agentrt_memoryrovol PRIVATE _FORTIFY_SOURCE=2)
            endif()
            target_compile_options(agentrt_memoryrovol PRIVATE -fPIE)
            target_compile_options(agentrt_memoryrovol PRIVATE -Wformat -Wformat-security)
            target_compile_options(agentrt_memoryrovol PRIVATE -fno-omit-frame-pointer)
        endif()

        # 链接器安全选项
        if(UNIX AND NOT APPLE)
            target_link_options(agentrt_memoryrovol PRIVATE -Wl,-z,relro -Wl,-z,now -pie)
        elseif(APPLE)
            target_link_options(agentrt_memoryrovol PRIVATE -Wl,-dead_strip -pie)
        endif()

        # 安装库（从源码构建时安装目标）
        install(TARGETS agentrt_memoryrovol DESTINATION lib)
    endif()

    # 安装头文件（根据构建模式选择安装范围）
    if(MEMORYROVOL_OSS)
        install(DIRECTORY include/ DESTINATION include/agentos/memoryrovol
                PATTERN "layer3_structure.h" EXCLUDE
                PATTERN "layer4_pattern.h" EXCLUDE
                PATTERN "forgetting.h" EXCLUDE
                PATTERN "llm_client.h" EXCLUDE
                PATTERN "binder.h" EXCLUDE
                PATTERN "unbinder.h" EXCLUDE
                PATTERN "relation.h" EXCLUDE
                PATTERN "sequence.h" EXCLUDE)
    else()
        install(DIRECTORY include/ DESTINATION include/agentos/memoryrovol)
    endif()

    # PRO 模式使用预编译库时安装库文件
    if(_mr_imported AND MEMORYROVOL_PRO_LIB)
        install(FILES "${MEMORYROVOL_PRO_LIB}" DESTINATION lib)
    endif()
endif()

# 单元测试
if(BUILD_TESTS)
    enable_testing()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests")
        add_subdirectory(tests)
    endif()
endif()

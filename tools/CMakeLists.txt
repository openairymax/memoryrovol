cmake_minimum_required(VERSION 3.20)

if(NOT TARGET agentos_memoryrovol)
    return()
endif()

find_package(OpenSSL REQUIRED)

add_executable(license_sign license_sign.c)

set_source_files_properties(
    license_sign.c
    PROPERTIES COMPILE_DEFINITIONS "AGENTOS_COMPLIANCE_IMPL"
)

target_link_libraries(license_sign PRIVATE OpenSSL::SSL OpenSSL::Crypto)

target_compile_options(license_sign PRIVATE -Wall -Wextra)

install(TARGETS license_sign DESTINATION bin)

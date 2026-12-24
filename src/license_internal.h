/**
 * @file license_internal.h
 * @brief MemoryRovol License 内部单元间契约（非对外 API）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.63：原 1509 行单文件 license.c 按职责拆为五单元（每件 < 500 行）：
 *   license.c           入口与公共 API（init/shutdown/reload/状态查询）
 *   license_parse.c     公钥 + Base64/CRC32 + RSA 验签 + JSON 解析
 *   license_trial.c     Trial 期限标记与写入配额
 *   license_crl.c       CRL 吊销列表与 OCSP 查询
 *   license_metering.c  使用量计量与配额
 *
 * 本头文件只承载跨单元共享的三项进程级状态与四个内部入口，
 * 不新增任何对外可见契约（对外契约仍以 include/license.h 为唯一来源）。
 */
#ifndef MEMORYROVOL_LICENSE_INTERNAL_H
#define MEMORYROVOL_LICENSE_INTERNAL_H

#include "../include/license.h"
#include "memory_compat.h"

#include <stddef.h>
#include <time.h>

/* 进程级许可证状态：由 license.c 定义，其余单元只读（parse 写入） */
extern airy_mr_license_status_t g_license_status;
extern int                      g_license_initialized;
extern airy_mr_mutex_t          g_license_mutex;

/* license_parse.c：读取 + 解析 + 验签 + 时效 + 写回 g_license_status */
int license_do_verify(const char *path);

/* license_parse.c：CRC32（trial 标记与计量持久化共用同一实现） */
uint32_t license_crc32(const unsigned char *data, size_t len);

/* license_json.c：base64 解码、许可证信封解包与已验签载荷解析 */
int lic_b64_dec(const char *src, size_t n, unsigned char *dst, size_t cap, size_t *out_len);
int lic_env_open(const char *content, const char **pay, size_t *pay_len, const char **sig, size_t *sig_len);
int lic_json_parse(const char *json, airy_mr_license_status_t *status);

/* license_store.c：数据目录路径、原子落盘与有界读取 */
int lic_store_path(const char *name, char *out, size_t out_size);
int lic_store_read(const char *path, char *buf, size_t cap, size_t *out_len);
int lic_store_write(const char *path, const char *data, size_t len);

/* license_metering.c：绑定计量持久化路径（不立即落盘） */
void license_metering_bind_persist(const char *path);

/* license_crl.c：释放吊销上下文并清零（shutdown 对称回收） */
void license_crl_release(void);

/* license_ocsp.c：OCSP 兼容端点查询（1=吊销，0=有效，-1=不可用） */
int lic_ocsp_check(const char *license_id, const char *url,
                   airy_mr_revocation_result_t *result, time_t now);
int lic_ocsp_post(const char *url, const char *body, char *resp, size_t cap,
                  size_t *out_len);

#endif /* MEMORYROVOL_LICENSE_INTERNAL_H */

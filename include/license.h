/**
 * @file license.h
 * @brief MemoryRovol License 离线验证接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 提供 RSA-4096 签名验证、4级分层授权、离线许可证管理。
 * 预编译闭源库内部使用，通过 __attribute__((constructor)) 自动初始化。
 */

#ifndef AGENTOS_LICENSE_H
#define AGENTOS_LICENSE_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief 授权级别（4级分层）
     */
    typedef enum
    {
        AGENTOS_LICENSE_TRIAL           = 0,  /* 试用版：100条+3秒延迟 */
        AGENTOS_LICENSE_PRO             = 1,  /* 专业版：L3解锁 */
        AGENTOS_LICENSE_ENTERPRISE      = 2,  /* 企业版：L4解锁 */
        AGENTOS_LICENSE_ENTERPRISE_PLUS = 3,  /* 企业增强版：全部功能 */
        AGENTOS_LICENSE_INVALID         = 255 /* 无效/未验证 */
    } agentos_license_level_t;

    /**
     * @brief 许可证状态
     */
    typedef struct
    {
        int                     valid;          /* 许可证是否有效 */
        agentos_license_level_t level;          /* 当前授权级别 */
        char                    license_id[64]; /* 许可证ID */
        char                    customer[128];  /* 客户标识 */
        time_t                  expires_at;     /* 过期时间戳 */
        time_t                  checked_at;     /* 最后验证时间 */
        uint32_t                feature_flags;  /* 功能标志位 */
    } agentos_license_status_t;

    /**
     * @brief 初始化许可证系统（通常由 constructor 自动调用）
     *
     * @param license_path 许可证文件路径（NULL 使用默认路径）
     * @return 0 成功，非零 错误码
     */
    int agentos_license_init(const char *license_path);

    /**
     * @brief 关闭许可证系统，释放资源
     */
    void agentos_license_shutdown(void);

    /**
     * @brief 获取当前许可证状态
     *
     * @return 许可证状态结构体指针（只读），失败返回 NULL
     */
    const agentos_license_status_t *agentos_license_get_status(void);

    /**
     * @brief 检查指定功能是否可用
     *
     * @param feature_flag 功能标志位
     * @return 1 可用，0 不可用
     */
    int agentos_license_check_feature(uint32_t feature_flag);

    /**
     * @brief 手动重新加载许可证文件
     *
     * @param license_path 新的许可证文件路径
     * @return 0 成功
     */
    int agentos_license_reload(const char *license_path);

    /* ========== 功能标志位定义 ========== */

#define AGENTOS_FEATURE_L1_RAW (1u << 0)       /* L1 原始存储 */
#define AGENTOS_FEATURE_L2_FEATURE (1u << 1)   /* L2 特征提取 */
#define AGENTOS_FEATURE_L3_STRUCTURE (1u << 2) /* L3 结构绑定 */
#define AGENTOS_FEATURE_L4_PATTERN (1u << 3)   /* L4 模式识别 */
#define AGENTOS_FEATURE_FORGETTING (1u << 4)   /* 遗忘引擎 */
#define AGENTOS_FEATURE_ATTRACTOR (1u << 5)    /* 吸引子网络 */
#define AGENTOS_FEATURE_PERSISTENCE (1u << 6)  /* 持久同调 */
#define AGENTOS_FEATURE_ASYNC (1u << 7)        /* 异步操作 */
#define AGENTOS_FEATURE_FAISS (1u << 8)        /* FAISS 加速索引 */

#define AGENTOS_ELICENSE (-16) /* License 验证失败 */

#define AGENTOS_TRIAL_MAX_RECORDS 100  /* Trial 最大记录数 */
#define AGENTOS_TRIAL_DELAY_SEC 3      /* Trial 写入延迟(秒) */
#define AGENTOS_TRIAL_DURATION_DAYS 14 /* Trial 试用期(天) */

    /* ========== 许可证吊销检查 (CRL/OCSP) ========== */

#define AGENTOS_REVOCATION_CHECK_INTERVAL_SEC 3600
#define AGENTOS_CRL_MAX_ENTRIES 4096
#define AGENTOS_CRL_MAX_FILE_SIZE (4 * 1024 * 1024)
#define AGENTOS_OCSP_TIMEOUT_SEC 10

    typedef enum
    {
        AGENTOS_REVOCATION_UNKNOWN     = 0,
        AGENTOS_REVOCATION_VALID       = 1,
        AGENTOS_REVOCATION_REVOKED     = 2,
        AGENTOS_REVOCATION_UNAVAILABLE = 3
    } agentos_revocation_status_t;

    typedef struct
    {
        agentos_revocation_status_t status;
        time_t                      last_checked;
        char                        revocation_reason[128];
    } agentos_revocation_result_t;

    int agentos_license_check_revocation(agentos_revocation_result_t *result);
    int agentos_license_load_crl(const char *crl_path);
    int agentos_license_set_ocsp_url(const char *ocsp_url);
    int agentos_license_is_revoked(void);

    /* ========== 使用量计量与配额限制 ========== */

#define AGENTOS_METERING_VERSION 1
#define AGENTOS_METERING_MAX_DIMENSIONS 8
#define AGENTOS_QUOTA_UNLIMITED ((uint64_t) - 1)

    typedef enum
    {
        AGENTOS_METER_RECORDS          = 0,
        AGENTOS_METER_API_CALLS        = 1,
        AGENTOS_METER_STORAGE_BYTES    = 2,
        AGENTOS_METER_VECTOR_DIMENSION = 3,
        AGENTOS_METER_RETRIEVAL_OPS    = 4,
        AGENTOS_METER_EMBEDDING_OPS    = 5,
        AGENTOS_METER_FORGETTING_OPS   = 6,
        AGENTOS_METER_LLM_CALLS        = 7
    } agentos_meter_type_t;

    typedef struct
    {
        uint64_t limits[AGENTOS_METERING_MAX_DIMENSIONS];
        uint64_t usage[AGENTOS_METERING_MAX_DIMENSIONS];
    } agentos_quota_t;

    int                    agentos_metering_init(void);
    void                   agentos_metering_shutdown(void);
    int                    agentos_metering_increment(agentos_meter_type_t type, uint64_t count);
    int                    agentos_metering_check_quota(agentos_meter_type_t type);
    uint64_t               agentos_metering_get_usage(agentos_meter_type_t type);
    uint64_t               agentos_metering_get_limit(agentos_meter_type_t type);
    const agentos_quota_t *agentos_metering_get_quota(void);
    int                    agentos_metering_persist(const char *path);
    int                    agentos_metering_restore(const char *path);
    int                    agentos_metering_reset(void);

#ifdef MEMORYROVOL_OSS
    #define MR_LICENSE_CHECK(feature) (0)
    #define MR_LICENSE_GUARD(feature, ret_var)                                                                         \
        do                                                                                                             \
        {                                                                                                              \
            ret_var = AGENTOS_ELICENSE;                                                                                \
            return AGENTOS_ELICENSE;                                                                                   \
        } while (0)
    #define MR_LICENSE_GUARD_VOID(feature)                                                                             \
        do                                                                                                             \
        {                                                                                                              \
            return;                                                                                                    \
        } while (0)
    #define MR_REVOCATION_CHECK(result)                                                                                \
        do                                                                                                             \
        {                                                                                                              \
            (result)->status               = AGENTOS_REVOCATION_VALID;                                                 \
            (result)->last_checked         = time(NULL);                                                               \
            (result)->revocation_reason[0] = '\0';                                                                     \
        } while (0)
    #define MR_METERING_CHECK(type) (0)
#else
    #define MR_LICENSE_CHECK(feature) agentos_license_check_feature(feature)
    #define MR_LICENSE_GUARD(feature, ret_var)                                                                         \
        do                                                                                                             \
        {                                                                                                              \
            if (!agentos_license_check_feature(feature))                                                               \
            {                                                                                                          \
                ret_var = AGENTOS_ELICENSE;                                                                            \
                return AGENTOS_ELICENSE;                                                                               \
            }                                                                                                          \
        } while (0)
    #define MR_LICENSE_GUARD_VOID(feature)                                                                             \
        do                                                                                                             \
        {                                                                                                              \
            if (!agentos_license_check_feature(feature))                                                               \
            {                                                                                                          \
                return;                                                                                                \
            }                                                                                                          \
        } while (0)
    #define MR_REVOCATION_CHECK(result) agentos_license_check_revocation(result)
    #define MR_METERING_CHECK(type) agentos_metering_check_quota(type)
#endif

    int      agentos_license_is_trial(void);
    int      agentos_license_trial_check_write(void);
    uint32_t agentos_license_trial_record_count(void);
    int      agentos_license_trial_expired(void);
    void     agentos_license_trial_delay(void);

#ifdef __cplusplus
}
#endif

#endif /* AGENTOS_LICENSE_H */

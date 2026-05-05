/**
 * @file license.h
 * @brief MemoryRovol License 离线验证接口
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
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
extern "C" {
#endif

/**
 * @brief 授权级别（4级分层）
 */
typedef enum {
    AGENTOS_LICENSE_TRIAL = 0,      /* 试用版：100条+3秒延迟 */
    AGENTOS_LICENSE_PRO = 1,        /* 专业版：L3解锁 */
    AGENTOS_LICENSE_ENTERPRISE = 2, /* 企业版：L4解锁 */
    AGENTOS_LICENSE_ENTERPRISE_PLUS = 3, /* 企业增强版：全部功能 */
    AGENTOS_LICENSE_INVALID = 255   /* 无效/未验证 */
} agentos_license_level_t;

/**
 * @brief 许可证状态
 */
typedef struct {
    int valid;                           /* 许可证是否有效 */
    agentos_license_level_t level;       /* 当前授权级别 */
    char license_id[64];                 /* 许可证ID */
    char customer[128];                  /* 客户标识 */
    time_t expires_at;                   /* 过期时间戳 */
    time_t checked_at;                   /* 最后验证时间 */
    uint32_t feature_flags;              /* 功能标志位 */
} agentos_license_status_t;

/**
 * @brief 初始化许可证系统（通常由 constructor 自动调用）
 *
 * @param license_path 许可证文件路径（NULL 使用默认路径）
 * @return 0 成功，非零 错误码
 */
int agentos_license_init(const char* license_path);

/**
 * @brief 关闭许可证系统，释放资源
 */
void agentos_license_shutdown(void);

/**
 * @brief 获取当前许可证状态
 *
 * @return 许可证状态结构体指针（只读），失败返回 NULL
 */
const agentos_license_status_t* agentos_license_get_status(void);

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
int agentos_license_reload(const char* license_path);

/* ========== 功能标志位定义 ========== */

#define AGENTOS_FEATURE_L1_RAW         (1u << 0)  /* L1 原始存储 */
#define AGENTOS_FEATURE_L2_FEATURE      (1u << 1)  /* L2 特征提取 */
#define AGENTOS_FEATURE_L3_STRUCTURE    (1u << 2)  /* L3 结构绑定 */
#define AGENTOS_FEATURE_L4_PATTERN      (1u << 3)  /* L4 模式识别 */
#define AGENTOS_FEATURE_FORGETTING      (1u << 4)  /* 遗忘引擎 */
#define AGENTOS_FEATURE_ATTRACTOR       (1u << 5)  /* 吸引子网络 */
#define AGENTOS_FEATURE_PERSISTENCE     (1u << 6)  /* 持久同调 */
#define AGENTOS_FEATURE_ASYNC           (1u << 7)  /* 异步操作 */
#define AGENTOS_FEATURE_FAISS           (1u << 8)  /* FAISS 加速索引 */

#define AGENTOS_ELICENSE                (-16)      /* License 验证失败 */

#define AGENTOS_TRIAL_MAX_RECORDS       100        /* Trial 最大记录数 */
#define AGENTOS_TRIAL_DELAY_SEC         3          /* Trial 写入延迟(秒) */
#define AGENTOS_TRIAL_DURATION_DAYS     14         /* Trial 试用期(天) */

#ifdef MEMORYROVOL_OSS
#define MR_LICENSE_CHECK(feature) (0)
#define MR_LICENSE_GUARD(feature, ret_var) do { ret_var = AGENTOS_ELICENSE; return AGENTOS_ELICENSE; } while(0)
#define MR_LICENSE_GUARD_VOID(feature) do { return; } while(0)
#else
#define MR_LICENSE_CHECK(feature) agentos_license_check_feature(feature)
#define MR_LICENSE_GUARD(feature, ret_var) do { \
    if (!agentos_license_check_feature(feature)) { \
        ret_var = AGENTOS_ELICENSE; \
        return AGENTOS_ELICENSE; \
    } \
} while(0)
#define MR_LICENSE_GUARD_VOID(feature) do { \
    if (!agentos_license_check_feature(feature)) { \
        return; \
    } \
} while(0)
#endif

int agentos_license_is_trial(void);
int agentos_license_trial_check_write(void);
uint32_t agentos_license_trial_record_count(void);
int agentos_license_trial_expired(void);
void agentos_license_trial_delay(void);

#ifdef __cplusplus
}
#endif

#endif /* AGENTOS_LICENSE_H */

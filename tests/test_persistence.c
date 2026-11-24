#include "layer4_pattern.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name) static void test_##name(void)
/* 失败必须反映在统计里：旧实现无论断言是否失败都计 passed 并打印 PASS，
 * 日志评审会误判为全绿（S30-P1-13 假绿灯收窄）。 */
#define RUN_TEST(name)                                                 \
    do {                                                               \
        int _failed_before = tests_failed;                             \
        printf("  [PERSIST] %-48s", #name);                            \
        test_##name();                                                 \
        if (tests_failed == _failed_before) {                          \
            tests_passed++;                                            \
            printf("PASS\n");                                          \
        }                                                              \
    } while (0)

#define ASSERT_EQ(a, b)                                                \
    do {                                                               \
        if ((a) != (b)) {                                              \
            printf("FAIL (line %d: %ld != %ld)\n",                     \
                   __LINE__, (intptr_t)(a), (intptr_t)(b));            \
            tests_failed++;                                            \
            return;                                                    \
        }                                                              \
    } while (0)

#define ASSERT_NOT_NULL(p)                                             \
    do {                                                               \
        if ((p) == NULL) {                                             \
            printf("FAIL (line %d: null)\n", __LINE__);                \
            tests_failed++;                                            \
            return;                                                    \
        }                                                              \
    } while (0)

/* ======================== 测试用例 ======================== */

static const char TEST_FILE[] = "/tmp/test_persistence_stub04.bin";

static void cleanup_test_file(void)
{
    remove(TEST_FILE);
}

TEST(basic_save_load_roundtrip)
{
    cleanup_test_file();

    const char *original = "MemoryRovol Layer4 Pattern Persistence\nSTUB-04 binary I/O test data.";
    size_t      orig_len = strlen(original) + 1;

    airy_err_t rc = airy_mr_persistence_save(TEST_FILE, original, orig_len);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    void  *loaded = NULL;
    size_t load_len = 0;

    rc = airy_mr_persistence_load(TEST_FILE, &loaded, &load_len);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(loaded);
    ASSERT_EQ(load_len, orig_len);
    ASSERT_EQ(memcmp(original, loaded, orig_len), 0);

    free(loaded);
    cleanup_test_file();
}

TEST(save_null_params_reject)
{
    const char *data = "test";

    airy_err_t rc = airy_mr_persistence_save(NULL, data, 4);
    ASSERT_EQ(rc, AIRY_EINVAL);

    rc = airy_mr_persistence_save(TEST_FILE, NULL, 4);
    ASSERT_EQ(rc, AIRY_EINVAL);

    rc = airy_mr_persistence_save(TEST_FILE, data, 0);
    ASSERT_EQ(rc, AIRY_EINVAL);
}

TEST(load_nonexistent_file)
{
    void  *data = NULL;
    size_t len  = 0;

    airy_err_t rc = airy_mr_persistence_load("/tmp/__nonexistent__stub04__.bin",
                                                   &data, &len);
    ASSERT_EQ(rc, AIRY_ENOENT);
    ASSERT_EQ(data, NULL);
    ASSERT_EQ(len, (size_t)0);
}

TEST(load_null_params_reject)
{
    airy_err_t rc = airy_mr_persistence_load(TEST_FILE, NULL, NULL);
    ASSERT_EQ(rc, AIRY_EINVAL);

    void  *data = NULL;
    size_t len  = 0;
    rc = airy_mr_persistence_load(NULL, &data, &len);
    ASSERT_EQ(rc, AIRY_EINVAL);
}

TEST(binary_data_roundtrip)
{
    cleanup_test_file();

    unsigned char original[256];
    for (int i = 0; i < 256; i++)
        original[i] = (unsigned char)i;

    airy_err_t rc = airy_mr_persistence_save(TEST_FILE, original, 256);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    void  *loaded = NULL;
    size_t load_len = 0;
    rc = airy_mr_persistence_load(TEST_FILE, &loaded, &load_len);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(loaded);
    ASSERT_EQ(load_len, (size_t)256);
    ASSERT_EQ(memcmp(original, loaded, 256), 0);

    free(loaded);
    cleanup_test_file();
}

TEST(empty_binary_data)
{
    cleanup_test_file();

    /* 空文件 edge case: load 应返回 EIO */
    FILE *fp = fopen(TEST_FILE, "wb");
    if (fp)
        fclose(fp);

    void  *data = NULL;
    size_t len  = 0;
    airy_err_t rc = airy_mr_persistence_load(TEST_FILE, &data, &len);
    /* 空文件：返回错误，不应崩溃 */
    ASSERT_EQ(rc, AIRY_EIO);

    cleanup_test_file();
}

TEST(overwrite_existing)
{
    cleanup_test_file();

    const char *first  = "First write.";
    const char *second = "Second write — overwritten.";

    airy_err_t rc = airy_mr_persistence_save(TEST_FILE, first, strlen(first) + 1);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    rc = airy_mr_persistence_save(TEST_FILE, second, strlen(second) + 1);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    void  *loaded = NULL;
    size_t load_len = 0;
    rc = airy_mr_persistence_load(TEST_FILE, &loaded, &load_len);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(loaded);
    ASSERT_EQ(strcmp((const char *)loaded, second), 0);

    free(loaded);
    cleanup_test_file();
}

TEST(large_data_roundtrip)
{
    cleanup_test_file();

    size_t large_size = 1024 * 1024;
    unsigned char *original = (unsigned char *)malloc(large_size);
    ASSERT_NOT_NULL(original);

    for (size_t i = 0; i < large_size; i++)
        original[i] = (unsigned char)((i * 7 + 13) & 0xFF);

    airy_err_t rc = airy_mr_persistence_save(TEST_FILE, original, large_size);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    void  *loaded = NULL;
    size_t load_len = 0;
    rc = airy_mr_persistence_load(TEST_FILE, &loaded, &load_len);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(loaded);
    ASSERT_EQ(load_len, large_size);
    ASSERT_EQ(memcmp(original, loaded, large_size), 0);

    free(original);
    free(loaded);
    cleanup_test_file();
}

/* ======================== 主入口 ======================== */

int main(void)
{
    printf("test_persistence: 文件持久化单元测试\n");
    printf("============================================\n");

    RUN_TEST(basic_save_load_roundtrip);
    RUN_TEST(save_null_params_reject);
    RUN_TEST(load_nonexistent_file);
    RUN_TEST(load_null_params_reject);
    RUN_TEST(binary_data_roundtrip);
    RUN_TEST(empty_binary_data);
    RUN_TEST(overwrite_existing);
    RUN_TEST(large_data_roundtrip);

    printf("============================================\n");
    printf("结果: %d passed, %d failed\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
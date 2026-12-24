/**
 * @file test_license_envelope.c
 * @brief 许可证信封解包与已验签载荷解析边界测试
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "license_internal.h"

#include <stdio.h>
#include <string.h>

static int g_failed = 0;

#define CHECK(c)                                                                                 \
    do                                                                                           \
    {                                                                                            \
        if (!(c))                                                                                \
        {                                                                                        \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                          \
            g_failed++;                                                                          \
        }                                                                                        \
    } while (0)

static void test_env_open(void)
{
    const char *pay = NULL;
    const char *sig = NULL;
    size_t      pl  = 0;
    size_t      sl  = 0;
    CHECK(lic_env_open("{\"payload\":\"QUJD\",\"signature\":\"REVG\"}", &pay, &pl, &sig, &sl) == 0);
    CHECK(pay && pl == 4 && memcmp(pay, "QUJD", 4) == 0);
    CHECK(sig && sl == 4 && memcmp(sig, "REVG", 4) == 0);
    CHECK(lic_env_open("{\"payload\":\"QUJD\",\"payload\":\"QUJD\",\"signature\":\"X\"}", &pay, &pl, &sig, &sl) != 0);
    CHECK(lic_env_open("{\"payload\":\"QUJD\",\"signature\":\"REVG\"}x", &pay, &pl, &sig, &sl) != 0);
    CHECK(lic_env_open("{\"payload\":\"QUJD\"}", &pay, &pl, &sig, &sl) != 0);
    CHECK(lic_env_open("{\"payload\":\"QU\\nJD\",\"signature\":\"REVG\"}", &pay, &pl, &sig, &sl) != 0);
}

static void test_b64_decode(void)
{
    unsigned char out[8];
    size_t        n = 0;
    CHECK(lic_b64_dec("QUJD", 4, out, sizeof(out), &n) == 0 && n == 3 && memcmp(out, "ABC", 3) == 0);
    CHECK(lic_b64_dec("QUJD====", 8, out, sizeof(out), &n) != 0);
    CHECK(lic_b64_dec("QU!D", 4, out, sizeof(out), &n) != 0);
    CHECK(lic_b64_dec("QQ==", 4, out, sizeof(out), &n) == 0 && n == 1 && out[0] == 'A');
}

static void test_payload_parse(void)
{
    airy_mr_license_status_t st;
    const char              *good =
        "{\"license_id\":\"MR-1\",\"customer\":\"Acme\",\"type\":\"enterprise\","
        "\"issued_at\":100,\"expires_at\":4102444800}";
    CHECK(lic_json_parse(good, &st) == 0);
    CHECK(st.level == AIRY_LICENSE_ENTERPRISE);
    CHECK((st.feature_flags & AIRY_FEATURE_L3_STRUCTURE) != 0);
    CHECK(st.expires_at == (time_t) 4102444800L);

    const char *inject =
        "{\"license_id\":\"MR-2\",\"customer\":\"x\\\",\\\"type\\\":\\\"enterprise_plus\","
        "\"type\":\"trial\",\"expires_at\":4102444800}";
    CHECK(lic_json_parse(inject, &st) == 0);
    CHECK(st.level == AIRY_LICENSE_TRIAL);
    CHECK(strcmp(st.customer, "x\",\"type\":\"enterprise_plus") == 0);

    CHECK(lic_json_parse("{\"license_id\":\"MR-3\",\"type\":\"bogus\",\"expires_at\":1}", &st) != 0);
    CHECK(lic_json_parse("{\"license_id\":\"MR-3\",\"type\":\"pro\"}", &st) != 0);
    CHECK(lic_json_parse("{\"license_id\":\"\",\"type\":\"pro\",\"expires_at\":1}", &st) != 0);
    CHECK(lic_json_parse("{\"license_id\":\"MR-3\",\"type\":\"pro\",\"expires_at\":\"1\"}", &st) != 0);
    CHECK(lic_json_parse("{\"license_id\":\"MR-3\",\"type\":\"pro\",\"expires_at\":1,}", &st) != 0);
}

int main(void)
{
    test_env_open();
    test_b64_decode();
    test_payload_parse();
    printf("test_license_envelope: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed ? 1 : 0;
}

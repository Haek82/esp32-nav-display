/* Table checks for nd_field_info(): every field has a real key, keys are
 * unique, and every field has a positive staleness limit. */
#include "unity.h"
#include "nd_fields.h"

#include <stdio.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

static void test_every_field_has_key(void)
{
    for (int i = 0; i < ND_F_COUNT; i++) {
        const nd_field_info_t *info = nd_field_info((nd_field_t)i);
        char msg[64];
        snprintf(msg, sizeof msg, "field %d has no info", i);
        TEST_ASSERT_NOT_NULL_MESSAGE(info, msg);
        TEST_ASSERT_NOT_NULL_MESSAGE(info->key, msg);
        snprintf(msg, sizeof msg, "field %d has an empty key", i);
        TEST_ASSERT_TRUE_MESSAGE(info->key[0] != '\0', msg);
        snprintf(msg, sizeof msg, "field %d has the fallback key \"?\"", i);
        TEST_ASSERT_TRUE_MESSAGE(strcmp(info->key, "?") != 0, msg);
    }
}

static void test_keys_are_unique(void)
{
    for (int i = 0; i < ND_F_COUNT; i++) {
        const char *ki = nd_field_info((nd_field_t)i)->key;
        for (int j = i + 1; j < ND_F_COUNT; j++) {
            const char *kj = nd_field_info((nd_field_t)j)->key;
            char msg[96];
            snprintf(msg, sizeof msg, "fields %d and %d both use key \"%s\"", i, j, ki);
            TEST_ASSERT_TRUE_MESSAGE(strcmp(ki, kj) != 0, msg);
        }
    }
}

static void test_stale_ms_is_positive(void)
{
    for (int i = 0; i < ND_F_COUNT; i++) {
        const nd_field_info_t *info = nd_field_info((nd_field_t)i);
        char msg[64];
        snprintf(msg, sizeof msg, "field %d (%s) has stale_ms 0", i, info->key);
        TEST_ASSERT_TRUE_MESSAGE(info->stale_ms > 0, msg);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_field_has_key);
    RUN_TEST(test_keys_are_unique);
    RUN_TEST(test_stale_ms_is_positive);
    return UNITY_END();
}

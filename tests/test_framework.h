#ifndef DESKARIUM_TEST_FRAMEWORK_H
#define DESKARIUM_TEST_FRAMEWORK_H

#include <math.h>
#include <stdio.h>

static int g_tests_run = 0;
static int g_tests_failed = 0;
static int g_cur_failed = 0;

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_cur_failed = 1; \
        return; \
    } \
} while (0)

#define TEST_ASSERT_MSG(cond, fmt, ...) do { \
    if (!(cond)) { \
        fprintf(stderr, "  FAIL %s:%d: " fmt "\n", __FILE__, __LINE__, __VA_ARGS__); \
        g_cur_failed = 1; \
        return; \
    } \
} while (0)

#define TEST_ASSERT_NEAR(actual, expected, eps) do { \
    double _a = (double)(actual); \
    double _e = (double)(expected); \
    if (!isfinite(_a) || fabs(_a - _e) > (double)(eps)) { \
        fprintf(stderr, "  FAIL %s:%d: %s=%.6f expected %.6f (+/- %.6f)\n", \
                __FILE__, __LINE__, #actual, _a, _e, (double)(eps)); \
        g_cur_failed = 1; \
        return; \
    } \
} while (0)

#define RUN_TEST(fn) do { \
    g_tests_run++; \
    g_cur_failed = 0; \
    fn(); \
    if (g_cur_failed) { \
        g_tests_failed++; \
        fprintf(stderr, "[FAIL] %s\n", #fn); \
    } else { \
        printf("[PASS] %s\n", #fn); \
    } \
} while (0)

#define TEST_SUMMARY() do { \
    printf("\n%d/%d tests passed.\n", g_tests_run - g_tests_failed, g_tests_run); \
    return g_tests_failed ? 1 : 0; \
} while (0)

#endif /* DESKARIUM_TEST_FRAMEWORK_H */

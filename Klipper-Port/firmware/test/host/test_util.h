// Minimal assertion helpers for the host tests.
#pragma once

#include <stdio.h>
#include <string.h>

static int test_failures;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);      \
            test_failures++;                                                     \
        }                                                                        \
    } while (0)

#define CHECK_INT(a, b)                                                          \
    do {                                                                         \
        long long _a = (a), _b = (b);                                            \
        if (_a != _b) {                                                          \
            printf("%s:%d: %s == %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); \
            test_failures++;                                                     \
        }                                                                        \
    } while (0)

#define CHECK_STR(a, b)                                                          \
    do {                                                                         \
        if (strcmp((a), (b)) != 0) {                                             \
            printf("%s:%d: %s == \"%s\", expected \"%s\"\n", __FILE__, __LINE__, #a, (a), (b)); \
            test_failures++;                                                     \
        }                                                                        \
    } while (0)

static inline int test_report(void)
{
    if (test_failures) {
        printf("%d check(s) failed\n", test_failures);
        return 1;
    }
    printf("all checks passed\n");
    return 0;
}

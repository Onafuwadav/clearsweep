// Tiny host test helper: CHECK(cond) counts a pass or fail; TEST_DONE() returns 0 or 1.

#ifndef CLEARSWEEP_TEST_H
#define CLEARSWEEP_TEST_H

#include <stdio.h>

static int test_passed;
static int test_failed;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (cond) {                                                        \
            test_passed++;                                                 \
        } else {                                                           \
            test_failed++;                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                  \
    } while (0)

#define TEST_DONE()                                                        \
    (printf("%s: %d passed, %d failed\n", __FILE__, test_passed,          \
            test_failed),                                                  \
     (test_failed == 0 && test_passed > 0) ? 0 : 1)

// CLEARSWEEP_TEST_H
#endif

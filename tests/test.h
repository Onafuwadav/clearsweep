/*
 * test.h: a tiny host test helper, no external library.
 *
 * Each test program is one .c file that includes this header.
 * CHECK(cond) records one pass or one fail (and prints the failing line).
 * TEST_DONE() prints the counts and returns a process exit code:
 * 0 if every check passed, 1 if any failed. `make test` stops on a non-zero exit.
 */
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

#endif /* CLEARSWEEP_TEST_H */

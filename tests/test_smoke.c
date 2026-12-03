/* test_smoke.c: proves the C test plumbing works. Replace with real tests later. */
#include "test.h"

int main(void)
{
    CHECK(1 + 1 == 2);
    CHECK(sizeof(int) >= 2);
    return TEST_DONE();
}

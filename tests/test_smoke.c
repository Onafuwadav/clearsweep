// Host test that only proves the C test plumbing builds and runs.

#include "test.h"

int main(void)
{
    CHECK(1 + 1 == 2);
    CHECK(sizeof(int) >= 2);
    return TEST_DONE();
}

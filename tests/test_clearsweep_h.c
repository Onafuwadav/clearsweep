/*
 * test_clearsweep_h.c: include/clearsweep.h builds on the host too (its _Static_assert lines
 * check every struct's size), and its fields sit where the guest expects them. The command
 * numbers need QNX's <devctl.h>, so they are checked only on QNX (tests/qnx/test_staged.c).
 */
#include "test.h"
#include "clearsweep.h"

#include <stddef.h>
#include <string.h>

int main(void)
{
    CHECK(strcmp(CS_PATH_FOCUS, "/dev/focus") == 0);
    CHECK(strcmp(CS_PATH_FOCUS_SIM, "/dev/focus_sim") == 0);
    /* Field offsets, worked out from the declarations: 8-byte fields packed in order. */
    CHECK(offsetof(struct cs_plan, t_end_ns) == 8);
    CHECK(offsetof(struct cs_plan, accel_um_s2) == 40);
    CHECK(offsetof(struct cs_pos, tile) == 24);
    CHECK(offsetof(struct cs_move_xy_out, tile) == 16);
    CHECK(offsetof(struct cs_pos_at_out, true_z_um) == 8);
    CHECK(offsetof(struct cs_pos_at_out, tile) == 16);
    return TEST_DONE();
}

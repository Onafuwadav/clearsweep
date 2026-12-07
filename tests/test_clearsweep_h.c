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

    /* camd and the frame store (task 11). */
    CHECK(strcmp(CS_PATH_CAM, "/dev/cam0") == 0);
    CHECK(strcmp(CS_STORE_NAME, "/clearsweep-frames") == 0);
    /* The magic number's bytes, lowest first, spell "CCSTORE1". */
    uint64_t magic = CS_STORE_MAGIC;
    CHECK(memcmp(&magic, "CCSTORE1", 8) == 0);
    CHECK(offsetof(struct cs_clock, period_ns) == 8);
    CHECK(offsetof(struct cs_capture_out, t_frame_ns) == 8);
    CHECK(offsetof(struct cs_capture_out, age_ns) == 16);
    CHECK(offsetof(struct cs_capture_out, missed) == 24);
    CHECK(offsetof(struct cs_capture_out, slot) == 32);
    CHECK(offsetof(struct cs_store_header, ready) == 12);
    CHECK(offsetof(struct cs_store_header, source_hash) == 56);
    CHECK(offsetof(struct cs_store_header, tiles) == 64);
    CHECK(offsetof(struct cs_store_header, frames) == 64 + 24 * 128);
    CHECK(offsetof(struct cs_store_frame, tile) == 8);
    CHECK(offsetof(struct cs_store_tile, z_min_um) == 8);

    /* focusd (task 12). */
    CHECK(strcmp(CS_FOCUSD_NAME, "clearsweep-focusd") == 0);
    CHECK(CS_FOCUSD_MSG_AUTOFOCUS > 0x1FF);   /* above QNX's _IO_MAX */
    CHECK(offsetof(struct cs_af_request, method) == 4);
    CHECK(offsetof(struct cs_af_request, z_centre_um) == 8);
    CHECK(offsetof(struct cs_af_request, z_range_um) == 16);
    CHECK(offsetof(struct cs_af_reply, sweep_id) == 8);
    CHECK(offsetof(struct cs_af_reply, peak_z_um) == 16);
    CHECK(offsetof(struct cs_af_reply, t_taken_ns) == 24);
    CHECK(offsetof(struct cs_af_reply, frames_captured) == 32);
    CHECK(offsetof(struct cs_af_reply, frames_timeout) == 48);
    return TEST_DONE();
}

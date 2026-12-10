// Host tests: include/clearsweep.h builds on the host and its fields sit where the guest expects.

#include "test.h"
#include "clearsweep.h"

#include <stddef.h>
#include <string.h>

int main(void)
{
    CHECK(strcmp(CS_PATH_FOCUS, "/dev/focus") == 0);
    CHECK(strcmp(CS_PATH_FOCUS_SIM, "/dev/focus_sim") == 0);
    // Field offsets, worked out from the declarations: 8-byte fields packed in order.
    CHECK(offsetof(struct cs_plan, t_end_ns) == 8);
    CHECK(offsetof(struct cs_plan, accel_um_s2) == 40);
    CHECK(offsetof(struct cs_pos, tile) == 24);
    CHECK(offsetof(struct cs_move_xy_out, tile) == 16);
    CHECK(offsetof(struct cs_pos_at_out, true_z_um) == 8);
    CHECK(offsetof(struct cs_pos_at_out, tile) == 16);

    // camd and the frame store.
    CHECK(strcmp(CS_PATH_CAM, "/dev/cam0") == 0);
    CHECK(strcmp(CS_STORE_NAME, "/clearsweep-frames") == 0);
    // The magic number's bytes, lowest first, spell "CCSTORE1".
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

    // focusd.
    CHECK(strcmp(CS_FOCUSD_NAME, "clearsweep-focusd") == 0);
    // above QNX's _IO_MAX
    CHECK(CS_FOCUSD_MSG_AUTOFOCUS > 0x1FF);
    CHECK(offsetof(struct cs_af_request, method) == 4);
    CHECK(offsetof(struct cs_af_request, z_centre_um) == 8);
    CHECK(offsetof(struct cs_af_request, z_range_um) == 16);
    CHECK(offsetof(struct cs_af_reply, sweep_id) == 8);
    CHECK(offsetof(struct cs_af_reply, peak_z_um) == 16);
    CHECK(offsetof(struct cs_af_reply, t_taken_ns) == 24);
    CHECK(offsetof(struct cs_af_reply, frames_captured) == 32);
    CHECK(offsetof(struct cs_af_reply, frames_timeout) == 48);

    // camd's FAULT and superd.
    CHECK(offsetof(struct cs_fault_in, tile) == 4);
    CHECK(offsetof(struct cs_fault_in, hang_ns) == 8);
    CHECK(offsetof(struct cs_fault_in, after_captures) == 16);
    CHECK(strcmp(CS_SUPERD_NAME, "clearsweep-superd") == 0);
    CHECK(CS_SUPERD_MSG_WAIT_CAMERA_OK > 0x1FF);
    CHECK(CS_SUPERD_MSG_WAIT_CAMERA_OK != CS_FOCUSD_MSG_AUTOFOCUS);
    CHECK(offsetof(struct cs_wait_ok_reply, t_ok_ns) == 8);
    CHECK(offsetof(struct cs_wait_ok_reply, restarts) == 16);
    CHECK(strcmp(CS_PINGS_NAME, "/clearsweep-pings") == 0);
    // The ping count is the first 8 bytes: what staged, camd and focusd read.
    CHECK(offsetof(struct cs_superd_counters, pings) == 0);
    CHECK(offsetof(struct cs_superd_counters, restarts) == 8);
    CHECK(offsetof(struct cs_superd_counters, ping_wait_max_ns) == 16);
    CHECK(offsetof(struct cs_superd_counters, camd_pid) == 24);

    // The stats ring.
    CHECK(strcmp(CS_STATS_NAME, "/clearsweep-stats") == 0);
    uint64_t smagic = CS_STATS_MAGIC;
    CHECK(memcmp(&smagic, "CCSTATS1", 8) == 0);
    CHECK(offsetof(struct cs_stats_header, slot_count) == 12);
    CHECK(offsetof(struct cs_stats_header, write_count) == 24);
    CHECK(offsetof(struct cs_stats_slot, e) == 8);
    CHECK(offsetof(struct cs_stats_entry, sweep_id) == 8);
    CHECK(offsetof(struct cs_stats_entry, z_est_um) == 32);
    CHECK(offsetof(struct cs_stats_entry, peak_z_um) == 48);
    CHECK(offsetof(struct cs_stats_entry, status) == 64);
    CHECK(offsetof(struct cs_stats_entry, frames_missed) == 72);
    return TEST_DONE();
}

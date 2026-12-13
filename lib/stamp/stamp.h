// Config, seed and run-info -> the stamp lines above and below every results CSV.

#ifndef CLEARSWEEP_STAMP_H
#define CLEARSWEEP_STAMP_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "../config/config.h"

#define STAMP_OK        0
// Bad argument: unknown format, empty writer, NULL pointer
#define STAMP_EINVAL   (-1)
// run-info.txt is missing a key, has an unknown one, or a bad value
#define STAMP_ERUNINFO (-2)
// The config has no valid run.base_seed and run.repeat
#define STAMP_ESEED    (-3)
// A file could not be read or written
#define STAMP_EIO      (-4)
// A file or value is past the limits below
#define STAMP_ETOOBIG  (-5)

#define STAMP_VERSION 1

// Format names and their column lines; a host test pins each one, so a change fails make test.
#define STAMP_FOCUSD_FRAME   "focusd-frame"
#define STAMP_COLS_FOCUSD_FRAME \
    "sweep_id,seq,frame_no,t_send_ns,t_reply_ns,t_frame_ns,age_ns,camd_missed,status," \
    "z_est_um,z_naive_um,score,in_fit"

#define STAMP_FOCUSD_SWEEP   "focusd-sweep"
#define STAMP_COLS_FOCUSD_SWEEP \
    "sweep_id,method,t_request_ns,t_reply_ns,z_start_um,z_end_um,clock_t0_ns," \
    "frames_captured,frames_used,frames_late,frames_timeout,peak_z_um,status," \
    "final_move_t0_ns,pings"

#define STAMP_SCAND_TILE     "scand-tile"
#define STAMP_COLS_SCAND_TILE \
    "scan_pos,tile,attempt,reason,sweep_id,t_start_ns,t_end_ns,status,peak_z_um," \
    "tile_result,pings,centre_offset_um"

#define STAMP_FAULT_LOG      "fault-log"
#define STAMP_COLS_FAULT_LOG "t_ns,process,event,scan_pos,detail,value"

#define STAMP_CAMD_FRAME     "camd-frame"
#define STAMP_COLS_CAMD_FRAME \
    "clock_t0_ns,frame_no,client,t_expose_ns,true_z_um,tile,plane_z_um,out_of_stack"

#define STAMP_STAGED_MOVE    "staged-move"
#define STAMP_COLS_STAGED_MOVE "t0_ns,kind,tile,z_target_um,true_z_end_um"

#define STAMP_INSPECTD_BURST "inspectd-burst"
#define STAMP_COLS_INSPECTD_BURST "seq,t_start_ns,t_end_ns"

#define STAMP_BENCH_REQUEST  "bench-request"
#define STAMP_COLS_BENCH_REQUEST "seq,t_send_ns,t_reply_ns,outcome,err,server_prio"

#define STAMP_M6_QNX_TIME    "m6-qnx-time"
#define STAMP_COLS_M6_QNX_TIME "metric,frame,ns"

// Every format name, NULL-terminated, in the order above.
extern const char *const stamp_formats[];

// Returns a format's column line, or NULL for an unknown format.
const char *stamp_columns(const char *format);

// run-info.txt's machine facts, kept as text exactly as the host wrote them; sizes in bytes.
#define STAMP_MAX_RUNINFO_TEXT 8192
#define STAMP_ERR_LEN          320

struct stamp_run_info {
    // 40 lower-case hex characters
    char git_commit[64];
    char qemu_version[256];
    char qemu_args[4096];
    char host_cpu[256];
    // "on" or "off"
    char kvm[4];
    // A whole number above 0
    char vcpus[16];
    // A whole number above 0, MB
    char guest_ram_mb[16];
    // Message from the last failing call, "" otherwise
    char err[STAMP_ERR_LEN];
};

// run-info.txt's "key = value" lines (value may hold '='; '#' and blank lines skipped) -> ri.
// STAMP_ERUNINFO, message in ri->err, for a missing, unknown, repeated or bad key.
int stamp_parse_run_info(struct stamp_run_info *ri, const char *text);

// Takes a path, reads and parses run-info.txt into *ri. Returns STAMP_EIO if it cannot be read.
int stamp_read_run_info(struct stamp_run_info *ri, const char *path);

// Writes format's stamp and column line to out, the seed from cfg; writer is the process name.
// On failure err says why and nothing more is written; the caller deletes the partial file.
int stamp_write(FILE *out, const char *format, const char *writer, struct config *cfg,
                const struct stamp_run_info *ri, char *err, size_t err_len);

// pings for stamp_close() when no superd runs; only bench-request may use it.
#define STAMP_PINGS_NONE INT64_C(-1)

// Takes superd's running ping total (read after the sweep, never during), writes "# pings: <n>"
// last. Writes nothing on a bad argument; returns STAMP_EIO if the flushed write failed.
int stamp_close(FILE *out, const char *format, int64_t pings, char *err, size_t err_len);

#endif

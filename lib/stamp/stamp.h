/*
 * stamp.h: write the stamp at the top of a results CSV. Plain C, no QNX calls.
 *
 * The stamp is fixed in docs/results-format.md ("The stamp"). It records the git commit, the
 * config file's name and full text, the seed, and the machine facts from run-info.txt, then
 * the format's column line. How a process uses it:
 *
 *     static struct stamp_run_info ri;
 *     if (stamp_read_run_info(&ri, path_to_run_info) != STAMP_OK) { print ri.err; exit; }
 *     ... later, after the sweep, when the CSV is written ...
 *     FILE *f = fopen(csv_path, "w");
 *     if (stamp_write(f, STAMP_FOCUSD_FRAME, "focusd", &cfg, &ri, err, sizeof err) != STAMP_OK)
 *         ...
 *     then one fprintf per row, with the fields in the order of STAMP_COLS_FOCUSD_FRAME;
 *     then, last, the closing stamp line:
 *     stamp_close(f, STAMP_FOCUSD_FRAME, pings, err, sizeof err);
 *
 * pings is superd's ping count, read from superd's read-only shared-memory counter when the
 * file is written (after a sweep, never during one). It is a running total since superd
 * started.
 *
 * The column lists below must equal the tables in docs/results-format.md. `make test` writes
 * one CSV per format with them and runs tools/check_results.py on the result, which reads the
 * doc, so a difference fails the build's tests.
 */
#ifndef CLEARSWEEP_STAMP_H
#define CLEARSWEEP_STAMP_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "../config/config.h"

#define STAMP_OK        0
#define STAMP_EINVAL   (-1) /* bad argument: unknown format, empty writer, NULL pointer */
#define STAMP_ERUNINFO (-2) /* run-info.txt is missing a key, has an unknown one, or a bad value */
#define STAMP_ESEED    (-3) /* the config has no valid run.base_seed and run.repeat */
#define STAMP_EIO      (-4) /* a file could not be read or written */
#define STAMP_ETOOBIG  (-5) /* a file or value is past the limits below */

#define STAMP_VERSION 1

/* Format names and their column lines, as in docs/results-format.md ("Formats"). */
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

/* Every format name, NULL-terminated, in the order above. */
extern const char *const stamp_formats[];

/* The column line for a format name, or NULL if the name is not a known format. */
const char *stamp_columns(const char *format);

/*
 * The machine facts from run-info.txt, as text, exactly as the host wrote them.
 * See docs/results-format.md ("run-info.txt").
 */
#define STAMP_MAX_RUNINFO_TEXT 8192
#define STAMP_ERR_LEN          320

struct stamp_run_info {
    char git_commit[64];       /* must be 40 lower-case hex characters */
    char qemu_version[256];
    char qemu_args[4096];
    char host_cpu[256];
    char kvm[4];               /* "on" or "off" */
    char vcpus[16];            /* a whole number above 0 */
    char guest_ram_mb[16];     /* a whole number above 0 */
    char err[STAMP_ERR_LEN];   /* message from the last failing call, "" otherwise */
};

/*
 * Parse the text of a run-info.txt. Lines are "key = value" (the value is everything after the
 * first '=', trimmed, so it may contain '='); lines starting with '#' and blank lines are
 * skipped. Every key is required; an unknown or repeated key is an error.
 */
int stamp_parse_run_info(struct stamp_run_info *ri, const char *text);

/* Read and parse run-info.txt at path. */
int stamp_read_run_info(struct stamp_run_info *ri, const char *path);

/*
 * Write the stamp and the column line for format to out. writer is the process name. The seed
 * is taken from cfg with config_seed() (which marks run.base_seed and run.repeat as asked for).
 * On failure, a message goes into err (err_len bytes) and nothing more is written; anything
 * already written stays in out, so the caller should delete a file whose stamp failed.
 */
int stamp_write(FILE *out, const char *format, const char *writer, struct config *cfg,
                const struct stamp_run_info *ri, char *err, size_t err_len);

/* Passed as pings to stamp_close() when no superd runs: only for STAMP_BENCH_REQUEST. */
#define STAMP_PINGS_NONE INT64_C(-1)

/*
 * Write the closing stamp line, "# pings: <pings>", after the last row. pings must be 0 or
 * more, or STAMP_PINGS_NONE (written "# pings: none"), which only the bench-request format
 * may use, since the benchmark runs without superd. Checks first and writes nothing on a bad
 * argument; flushes, and returns STAMP_EIO if the write failed.
 */
int stamp_close(FILE *out, const char *format, int64_t pings, char *err, size_t err_len);

#endif /* CLEARSWEEP_STAMP_H */

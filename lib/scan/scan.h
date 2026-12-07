/*
 * scan.h: the parts of scand (task 13) that are plain rules and file handling: the scan order,
 * what to do after each AUTOFOCUS reply, and the progress file. Plain C (POSIX file calls, no
 * QNX calls), so it builds and is tested on the Ubuntu host (tests/test_scan.c).
 *
 * docs/plan.md: "scand scans in snake order", "scand saves progress atomically", "When things
 * fail", "EDGE means something different on a blood tile", Flow A step 10.
 */
#ifndef CLEARSWEEP_SCAN_H
#define CLEARSWEEP_SCAN_H

#include <stddef.h>
#include <stdint.h>

#include "../tiles/tiles.h"

#define SCAN_OK       0
#define SCAN_EINVAL  (-1)   /* a bad argument */
#define SCAN_EFORMAT (-2)   /* a progress file that is not valid */
#define SCAN_EIO     (-3)   /* a file could not be written, flushed or renamed */

#define SCAN_ERR_LEN 320

/* ---- the order ----------------------------------------------------------------------------- */

/*
 * The tiles of one stack in snake order, written into out[] (at most max): rows are the tiles
 * that share one tile_y, rows in increasing y; the first row in increasing x, the next in
 * decreasing x, and so on. This is tools/neighbour_check.py's order (snake_order(), rows share
 * one y), which tests/test_scan.c and tools/test_snake_order.py check against the same fixture.
 * A stack with one tile (zea/8, USAF/11) gives that one tile.
 * Returns the number of tiles written, or SCAN_EINVAL (no such stack in t, max too small, a
 * NULL pointer).
 */
int scan_snake_order(const struct tiles *t, const char *stack, int *out, int max);

/* ---- what to do after a reply ------------------------------------------------------------- */

enum scan_action {
    SCAN_DONE = 0,       /* OK: the tile is finished */
    SCAN_FLAGGED,        /* finished but flagged: LOW_SIGNAL; EDGE on a blood tile; EDGE again
                            after the widened retry */
    SCAN_EDGE_RETRY,     /* EDGE on zea or USAF, not yet retried: widen by half on each side
                            (range x 2, same centre) and call again, once */
    SCAN_FAULT_REPEAT,   /* CAMERA_FAULT: WAIT_CAMERA_OK to superd, then repeat the tile from
                            the start */
    SCAN_STOP            /* anything else (ERROR, or a status scand does not know): stop the
                            scan with a clear error */
};

/* What scand does after focusd's reply with CS_AF_ status af_status. is_blood: the tile is a
 * blood tile (stack tile_example). edge_retried: this tile has already had its widened retry.
 * BUSY is not handled here: scand waits and sends the same call again, with no row. */
enum scan_action scan_decide(int af_status, int is_blood, int edge_retried);

/* The scand-tile format's tile_result for an action: "done", "flagged", or "retry" (another
 * attempt follows); NULL for SCAN_STOP. */
const char *scan_tile_result_name(enum scan_action a);

/* ---- drift tracking: where the next sweep is centred ------------------------------------- */

/*
 * docs/notes/decisions.md, "Drift tracking (m24)" and "Drift tracking subtracts the scan's
 * baseline (m24 follow-up)". Each tile's sweep is centred on its own stack middle plus a carried
 * offset, in um. For an OK tile, e = its fitted peak minus its stack middle. The first OK tile
 * of the scan (or the first after a reset) sets the baseline, e_0; the offset carried to the
 * next tile is then the last OK tile's e minus e_0. So it follows only how far focus has moved
 * since the baseline (the stage's slow drift moves focusd's peak, in commanded z, by the drift
 * so far), not each tile's own fixed focus position within its stack. Range, speed and method
 * are unchanged.
 *
 * last_status says what came before this call. It is a CS_AF_ status of the previous tile's
 * last call, or one of these:
 */
#define SCAN_PREV_NONE        (-1)   /* nothing yet: the first tile, or scand has just started
                                        or resumed. A reset: offset 0, no baseline. */
#define SCAN_PREV_CALL_FAILED (-2)   /* the previous call failed (focusd unreachable or ERROR):
                                        not OK, so a reset. */
#define SCAN_PREV_SAME_TILE   (-3)   /* this call repeats the same tile (a fault repeat or an
                                        EDGE retry): it keeps the offset the tile started with,
                                        and the baseline. */

/* The tracker's state, carried from one call to the next. Start (and resume) from all zeros. */
struct scan_track {
    int    have_base;   /* 1 once an OK tile has set the baseline; 0 after any reset */
    double base_um;     /* the baseline e_0, um (meaningful only with have_base) */
    double offset_um;   /* the offset of the call being made, um */
    double dropped_um;  /* SCAN_OFFSET_RESET_SIZE only: the offset that was dropped, um */
};

enum scan_offset_why {
    SCAN_OFFSET_ZERO = 0,     /* reset: start or resume, or the previous result was not OK;
                                 offset 0 and the baseline cleared */
    SCAN_OFFSET_BASELINE,     /* the previous tile was the first OK one since a reset: its e
                                 becomes the baseline; offset 0 */
    SCAN_OFFSET_CARRIED,      /* last OK tile's e minus the baseline */
    SCAN_OFFSET_KEPT,         /* the same tile again: offset and baseline unchanged */
    SCAN_OFFSET_RESET_SIZE    /* would have been more than half this tile's stack range
                                 (2 um on blood tiles): a reset (offset 0, baseline cleared,
                                 dropped_um set); scand logs offset_reset */
};

/*
 * Update *s for the next call and return why its offset (s->offset_um) has that value.
 *   last_status      as above
 *   last_peak_um     the previous tile's fitted peak, from focusd's reply (read only when
 *                    last_status is CS_AF_OK)
 *   last_mid_um      the previous tile's stack middle (ditto)
 *   half_range_um    half of THIS tile's stack range: the cap. An offset whose size is more
 *                    than this is reset (exactly this size is kept).
 * A non-finite peak or middle is treated as not OK. s NULL: SCAN_OFFSET_ZERO, nothing written.
 * Plain arithmetic, no I/O: tests/test_scan.c covers every case.
 */
enum scan_offset_why scan_next_offset(struct scan_track *s, int last_status, double last_peak_um,
                                      double last_mid_um, double half_range_um);

/* ---- the progress file ---------------------------------------------------------------------- */

#define SCAN_NAME_LEN 128

/*
 * What the progress file holds. The first six fields say WHICH scan it is; scand resumes from a
 * file only if all six match the scan it was started for, so a file from another config is
 * never taken for this one. next_pos is the first scan position (from 1) not yet finished; it
 * is tiles + 1 once the scan is complete.
 *
 * The file is text, one "key value" per line, in this order, after one comment line:
 *     # scand progress: written by scand (temporary file, fsync, rename)
 *     config_file <the config file's name, without folders>
 *     config_hash <16 hex digits: FNV-1a of the config file's text>
 *     seed <run.base_seed + run.repeat>
 *     stack <tile_example, zea/8 or USAF/11>
 *     method <clearsweep, flowb, flowb_ramps or stopgo>
 *     tiles <scan positions in the scan>
 *     next_pos <first unfinished scan position>
 */
struct scan_progress {
    char     config_file[SCAN_NAME_LEN];
    uint64_t config_hash;
    uint64_t seed;
    char     stack[TILES_STACK_LEN];
    char     method[32];
    int      tiles;
    int      next_pos;
};

/* Write p as the file's text into buf (len bytes). SCAN_OK, or SCAN_EINVAL if a name holds a
 * space or a line break, a count is out of range (tiles 1 .. TILES_MAX, next_pos 1 ..
 * tiles + 1), or buf is too small. */
int scan_progress_format(const struct scan_progress *p, char *buf, size_t len);

/* Parse the file's text. SCAN_OK, or SCAN_EFORMAT with a message in err (err_len bytes) naming
 * the line: a missing, repeated, unknown or out-of-order key, a bad number, or a count out of
 * range as above. */
int scan_progress_parse(struct scan_progress *p, const char *text, char *err, size_t err_len);

/* 1 if a and b describe the same scan (the first six fields), else 0. */
int scan_progress_same_scan(const struct scan_progress *a, const struct scan_progress *b);

/*
 * Replace the file at path with text, so that a crash at any moment leaves either the whole
 * old file or the whole new one, never half of either (plan, "scand saves progress
 * atomically"): write <path>.tmp, fsync() it (the bytes reach the disk), rename() it over
 * path (one step in the file system), then fsync() the folder (the rename itself reaches the
 * disk). SCAN_OK, or SCAN_EIO with a message in err; on failure the old file is untouched and
 * the temporary file is removed.
 */
int scan_save_atomic(const char *path, const char *text, size_t len, char *err, size_t err_len);

#endif /* CLEARSWEEP_SCAN_H */

// scand's rules: snake order, the action after each AUTOFOCUS reply, drift tracking, progress file.

#ifndef CLEARSWEEP_SCAN_H
#define CLEARSWEEP_SCAN_H

#include <stddef.h>
#include <stdint.h>

#include "../tiles/tiles.h"

#define SCAN_OK       0
// A bad argument
#define SCAN_EINVAL  (-1)
// A progress file that is not valid
#define SCAN_EFORMAT (-2)
// A file could not be written, flushed or renamed
#define SCAN_EIO     (-3)

#define SCAN_ERR_LEN 320

// stack -> its tiles in out[] in snake order (rows by tile_y, x alternately up and down); count.
// SCAN_EINVAL if there is no such stack or max is too small.
int scan_snake_order(const struct tiles *t, const char *stack, int *out, int max);

enum scan_action {
    // OK: the tile is finished
    SCAN_DONE = 0,
    // Finished but flagged: LOW_SIGNAL, EDGE on a blood tile, or EDGE again after the retry
    SCAN_FLAGGED,
    // EDGE on zea or USAF, not yet retried: double the range about the same centre and call once
    // more
    SCAN_EDGE_RETRY,
    // CAMERA_FAULT: WAIT_CAMERA_OK to superd, then repeat the tile from the start
    SCAN_FAULT_REPEAT,
    // ERROR or an unknown status: stop the scan with a clear error
    SCAN_STOP
};

// Takes focusd's CS_AF_ status, whether the tile is blood and whether it was already widened;
// returns what scand does next. BUSY is not handled here: scand resends the same call.
enum scan_action scan_decide(int af_status, int is_blood, int edge_retried);

// Returns the scand-tile tile_result for an action, "done", "flagged" or "retry"; NULL for
// SCAN_STOP.
const char *scan_tile_result_name(enum scan_action a);

// Drift tracking: a sweep is centred on its stack middle plus the last OK tile's (peak - middle)
// less the first OK tile's, so it follows the drift since the baseline, not each tile's own focus.

// Previous result: nothing yet (first tile, start or resume); a reset.
#define SCAN_PREV_NONE        (-1)
// The previous call failed (focusd unreachable or ERROR): a reset.
#define SCAN_PREV_CALL_FAILED (-2)
// The same tile again (fault repeat or EDGE retry): keeps its starting offset and the baseline.
#define SCAN_PREV_SAME_TILE   (-3)

// Tracker state carried between calls; start and resume from all zeros.
struct scan_track {
    // 1 once an OK tile has set the baseline; 0 after any reset
    int    have_base;
    // The baseline (peak - middle) in µm, meaningful only with have_base
    double base_um;
    // The offset of the call being made, µm
    double offset_um;
    // With SCAN_OFFSET_RESET_SIZE only: the offset dropped, µm
    double dropped_um;
};

enum scan_offset_why {
    // Reset: start, resume or a result that was not OK; offset 0 and no baseline
    SCAN_OFFSET_ZERO = 0,
    // The previous tile was the first OK one since a reset: it sets the baseline; offset 0
    SCAN_OFFSET_BASELINE,
    // Last OK tile's (peak - middle) minus the baseline
    SCAN_OFFSET_CARRIED,
    // The same tile again: offset and baseline unchanged
    SCAN_OFFSET_KEPT,
    // Over half this tile's stack range (2 µm on blood tiles): a reset with dropped_um set; scand
    // logs offset_reset
    SCAN_OFFSET_RESET_SIZE
};

// Takes the previous status, its peak and stack middle (µm, read only after OK) and half this
// tile's range (µm, the cap); updates *s and returns why its offset is what it is.
enum scan_offset_why scan_next_offset(struct scan_track *s, int last_status, double last_peak_um,
                                      double last_mid_um, double half_range_um);

#define SCAN_NAME_LEN 128

// The progress file: scand resumes only if the first six fields match its scan, so a file from
// another config is never taken for this one. next_pos is the first unfinished position, from 1.
struct scan_progress {
    char     config_file[SCAN_NAME_LEN];
    uint64_t config_hash;
    uint64_t seed;
    char     stack[TILES_STACK_LEN];
    char     method[32];
    int      tiles;
    int      next_pos;
};

// Takes a progress record, writes the file's text into buf. Returns SCAN_EINVAL if a name holds a
// space or line break, a count is out of range or buf is too small.
int scan_progress_format(const struct scan_progress *p, char *buf, size_t len);

// Takes the file's text and fills *p. Returns SCAN_EFORMAT with err naming the line for a missing,
// repeated, unknown or out-of-order key, a bad number or a count out of range.
int scan_progress_parse(struct scan_progress *p, const char *text, char *err, size_t err_len);

// Returns 1 if a and b describe the same scan (the first six fields), else 0.
int scan_progress_same_scan(const struct scan_progress *a, const struct scan_progress *b);

// path, text -> path replaced so a crash leaves the whole old or whole new file (temp, rename).
// SCAN_EIO with err set: the old file stays, or, if only the folder sync failed, the new one.
int scan_save_atomic(const char *path, const char *text, size_t len, char *err, size_t err_len);

#endif

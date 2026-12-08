// Frame store: index.txt and stacks.conf -> shared memory superd fills and others map read-only.

#ifndef CLEARSWEEP_STORE_H
#define CLEARSWEEP_STORE_H

#include <stddef.h>
#include <stdint.h>

#include "clearsweep.h"

#define STORE_OK        0
// A file could not be read, or a frame file has the wrong size
#define STORE_EIO      (-1)
// index.txt or stacks.conf is not valid, or a check failed
#define STORE_EFORMAT  (-2)
// More frames, or a longer line or name, than the limits
#define STORE_ETOOBIG  (-3)
// The store's ready flag is not set
#define STORE_ENOTREADY (-4)
// The header is not a valid store (magic, sizes, tables)
#define STORE_EBADSTORE (-5)
// store_nearest(): the tile is not in the store
#define STORE_ENOTILE  (-6)
// A bad argument (NULL, a z that is not finite, a short buffer)
#define STORE_EINVAL   (-7)

#define STORE_ERR_LEN  320
// A frame file's path relative to the frames folder, in bytes
#define STORE_PATH_LEN 512

struct store_plan {
    // The header to write; ready = 0
    struct cs_store_header h;
    char frames_dir[STORE_PATH_LEN];
    // Each slot's file, from index.txt
    char file[CS_STORE_FRAMES_MAX][STORE_PATH_LEN / 4];
    // Message from the last failing call
    char err[STORE_ERR_LEN];
};

// Returns frames_offset for this header layout: its size rounded up to a whole CS_STORE_PAGE.
uint64_t store_frames_offset(void);

// frames folder, stacks.conf ("<stack>" or "<stack> <tile_x> <tile_y>") -> slots in tile, z order.
// Reads no frame. Returns a STORE_ code; p->err names the file and line.
int store_plan_load(struct store_plan *p, const char *frames_dir, const char *stacks_conf);

// Fills the store at base (len >= total_bytes): header, frames, then ready = 1 with a release
// store, so a reader that sees ready sees the rest. On failure ready stays 0 and p->err says why.
int store_fill(struct store_plan *p, void *base, size_t len);

// Checks a mapped store before use: magic, version, ready flag (acquire load), sizes and tables.
// Returns STORE_ENOTREADY, STORE_EBADSTORE or STORE_EINVAL with a message in err.
int store_check(const void *base, size_t len, char *err, size_t err_len);

// tile, z (µm) -> slot of the nearest plane (the lower on a tie) and whether z is outside them.
// STORE_ENOTILE, or STORE_EINVAL for a non-finite z; needs a header store_check() accepted.
int store_nearest(const struct cs_store_header *h, int tile, double z_um, int *slot,
                  int *out_of_stack);

// Returns the first pixel of a slot's frame; only for a checked store and a slot below frame_count.
const uint8_t *store_pixels(const void *base, int slot);

// Start value for store_fnv1a().
#define STORE_FNV_START UINT64_C(0xcbf29ce484222325)
// Returns the 64-bit FNV-1a hash h continued over n bytes of data.
uint64_t store_fnv1a(uint64_t h, const void *data, size_t n);

#endif

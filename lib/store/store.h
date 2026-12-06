/*
 * store.h: build, check and read the shared frame store. Plain C, no QNX calls, so it builds
 * and is tested on the Ubuntu host (tests/test_store.c); superd, camd and the QNX tests use it.
 *
 * The store's layout is in include/clearsweep.h ("The frame store"). How it is used:
 *
 *   superd (the loader):
 *     static struct store_plan plan;          (about 360 KB: keep it off the stack)
 *     store_plan_load(&plan, frames_folder, stacks_conf_path);   which frames, which slots
 *     ... create a shared-memory object of plan.h.total_bytes bytes, map it read-write ...
 *     store_fill(&plan, base, size);          copy the header and every frame, ready flag last
 *
 *   camd, focusd, inspectd (readers, the object mapped read-only):
 *     store_check(base, size, err, sizeof err);   refuses a store that is not ready or not sane
 *     store_nearest(hdr, tile, true_z, &slot, &out_of_stack);
 *     store_pixels(base, slot);
 *
 * stacks.conf: which stacks go into the store (docs/plan.md, "Frames sit in shared memory").
 * One entry per line; '#' starts a comment; blank lines are skipped; words are separated by
 * spaces or tabs. An entry is either
 *     <stack>                    every tile of that stack in index.txt, or
 *     <stack> <tile_x> <tile_y>  one tile (whole numbers, in steps, as in index.txt)
 * where <stack> is tile_example, zea/8 or USAF/11. Refused, with the file and line named: any
 * other stack, a tile that is not in index.txt, a stack with no tile in index.txt, a tile
 * listed twice (also through a whole-stack line), more than three words, an empty list.
 *
 * Slots: the listed tiles in tile-number order (lib/tiles' numbering of the whole index.txt,
 * the numbering staged reports), and within a tile its planes in order of z, lowest first.
 * Every loaded frame must have the same width and height, two planes of one tile may not have
 * the same z, and every frame file must hold exactly width x height bytes.
 */
#ifndef CLEARSWEEP_STORE_H
#define CLEARSWEEP_STORE_H

#include <stddef.h>
#include <stdint.h>

#include "clearsweep.h"

#define STORE_OK        0
#define STORE_EIO      (-1)  /* a file could not be read, or a frame file has the wrong size */
#define STORE_EFORMAT  (-2)  /* index.txt or stacks.conf is not valid, or a check failed */
#define STORE_ETOOBIG  (-3)  /* more frames, a longer line or name than the limits */
#define STORE_ENOTREADY (-4) /* the store's ready flag is not set */
#define STORE_EBADSTORE (-5) /* the store's header is not a valid store (magic, sizes, tables) */
#define STORE_ENOTILE  (-6)  /* store_nearest(): the tile is not in the store */
#define STORE_EINVAL   (-7)  /* a bad argument (NULL, a z that is not finite, a short buffer) */

#define STORE_ERR_LEN  320
#define STORE_PATH_LEN 512   /* a frame file's path, relative to the frames folder */

struct store_plan {
    struct cs_store_header h;                         /* the header to write; ready = 0 */
    char frames_dir[STORE_PATH_LEN];                  /* the frames folder */
    char file[CS_STORE_FRAMES_MAX][STORE_PATH_LEN / 4];   /* each slot's file, from index.txt */
    char err[STORE_ERR_LEN];                          /* message from the last failing call */
};

/* frames_offset for a header of this layout: sizeof(struct cs_store_header) rounded up to a
 * whole page (CS_STORE_PAGE). */
uint64_t store_frames_offset(void);

/*
 * Read <frames_dir>/index.txt and stacks_conf, check them (see the top of this file) and work
 * out the store: every slot's tile, plane and z, the tile table, the sizes and source_hash.
 * Reads no frame file. Returns a STORE_ code; on failure p->err names the file and line.
 */
int store_plan_load(struct store_plan *p, const char *frames_dir, const char *stacks_conf);

/*
 * Fill a store at base (len bytes, at least p->h.total_bytes): the header with ready = 0, then
 * every frame's pixels from its file, then, last, the ready flag (a release store, so a reader
 * that sees ready = 1 also sees everything written before it). Returns a STORE_ code; on
 * failure the ready flag stays 0 and p->err names the file.
 */
int store_fill(struct store_plan *p, void *base, size_t len);

/*
 * Check a mapped store of len bytes before using it: the magic number, the format version,
 * the ready flag (an acquire load), every size and offset, and that the tile and frame tables
 * agree (each tile's slots in range, in order of z, naming that tile). Returns STORE_OK,
 * STORE_ENOTREADY, STORE_EBADSTORE or STORE_EINVAL, with a message in err.
 */
int store_check(const void *base, size_t len, char *err, size_t err_len);

/*
 * The slot of the plane in tile's stack nearest z_um; when z_um is exactly half way between two
 * planes, the lower one. *out_of_stack is 1 if z_um is below the stack's lowest plane or above
 * its highest (then the slot is that edge plane, as the plan says: "Frames from outside the
 * stack that nobody scores show the nearest edge plane"), 0 otherwise.
 * Returns STORE_OK, STORE_ENOTILE (tile not in the store) or STORE_EINVAL (z not finite).
 * Only for a header store_check() accepted.
 */
int store_nearest(const struct cs_store_header *h, int tile, double z_um, int *slot,
                  int *out_of_stack);

/* The first pixel of slot's frame. Only for a store store_check() accepted and a slot below
 * frame_count. */
const uint8_t *store_pixels(const void *base, int slot);

/* 64-bit FNV-1a hash (a simple, well-known byte hash) of n bytes, continuing from h. Start with
 * STORE_FNV_START. */
#define STORE_FNV_START UINT64_C(0xcbf29ce484222325)
uint64_t store_fnv1a(uint64_t h, const void *data, size_t n);

#endif /* CLEARSWEEP_STORE_H */

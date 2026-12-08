// Frames' index.txt -> numbered tiles: blood by tile_y then tile_x, then zea, then USAF.

#ifndef CLEARSWEEP_TILES_H
#define CLEARSWEEP_TILES_H

#include <stdint.h>

#define TILES_OK        0
// The file could not be read
#define TILES_EIO      (-1)
// A line is not a valid index line, or a check failed
#define TILES_EFORMAT  (-2)
// More tiles, planes or line length than the limits below
#define TILES_ETOOBIG  (-3)

// The real index has 102: 100 blood tiles, zea/8, USAF/11
#define TILES_MAX        128
// Planes per tile; zea/8 has the most, 100
#define TILES_MAX_PLANES 128
#define TILES_STACK_LEN  32
#define TILES_ERR_LEN    320

#define TILES_STACK_BLOOD "tile_example"
#define TILES_STACK_ZEA   "zea/8"
#define TILES_STACK_USAF  "USAF/11"

struct tiles_tile {
    // One of the three names above
    char    stack[TILES_STACK_LEN];
    // tile_x and tile_y in steps; 0 for zea/8 and USAF/11
    int64_t x_steps, y_steps;
    // Planes in the stack
    int     planes;
    // Lowest and highest plane, absolute stage z in µm
    double  z_min_um, z_max_um;
};

struct tiles {
    // Tiles in use, t[0] .. t[n-1] in tile-number order
    int n;
    struct tiles_tile t[TILES_MAX];
    // Message from the last failing call, "" otherwise
    char err[TILES_ERR_LEN];
};

// index.txt ('#' and blank lines skipped, nine space-separated columns) -> numbered tiles in t.
// TILES_EFORMAT, err naming the line, for a bad line or stack. Not thread-safe.
int tiles_load(struct tiles *t, const char *path);

// Returns the tile number of (stack, x, y), or -1 if there is no such tile.
int tiles_find(const struct tiles *t, const char *stack, int64_t x_steps, int64_t y_steps);

#endif

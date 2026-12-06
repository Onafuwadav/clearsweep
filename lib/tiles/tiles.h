/*
 * tiles.h: the tile list, read from the frames' index.txt (written by tools/convert.py).
 * Plain C, no QNX calls.
 *
 * A "tile" is one recorded focal stack: each blood-smear tile of tile_example, and zea/8 and
 * USAF/11, each counted as one tile. Tiles are numbered from 0, in this order:
 *   1. the tile_example tiles, sorted by tile_y, then by tile_x (both as numbers, in steps);
 *   2. zea/8;
 *   3. USAF/11.
 * This is the numbering in include/clearsweep.h and in tools/analyse.py (class References);
 * tests/test_tiles.c and tools/test_tile_numbering.py check both against one fixture
 * (tests/fixtures/tiles/index.txt), so they cannot drift apart unnoticed.
 *
 * index.txt: lines starting with '#' and blank lines are skipped; every other line has the nine
 * columns "stack tile_x tile_y plane z_steps z_um width height file", separated by one space.
 * z_um is the plane's absolute stage height in um (plan: "Every tile sits at its real stage
 * height").
 *
 * Checks (each failure leaves a message naming the file and line in tiles->err):
 *   - every line has exactly the nine columns, with whole numbers where expected and a finite z;
 *   - the stack is tile_example, zea/8 or USAF/11 (any other stack is refused);
 *   - zea/8 and USAF/11 each have exactly one (tile_x, tile_y);
 *   - no tile has two planes with the same plane number;
 *   - at most TILES_MAX tiles.
 * No memory is allocated: struct tiles holds everything. tiles_load() uses one static work
 * table, so call it from one thread at a time (processes read the index once, at start).
 */
#ifndef CLEARSWEEP_TILES_H
#define CLEARSWEEP_TILES_H

#include <stdint.h>

#define TILES_OK        0
#define TILES_EIO      (-1)  /* the file could not be read */
#define TILES_EFORMAT  (-2)  /* a line is not a valid index line, or a check above failed */
#define TILES_ETOOBIG  (-3)  /* more tiles, planes or line length than the limits below */

#define TILES_MAX        128   /* the real index has 102: 100 blood tiles, zea/8, USAF/11 */
#define TILES_MAX_PLANES 128   /* planes per tile; zea/8 has 100, the most */
#define TILES_STACK_LEN  32
#define TILES_ERR_LEN    320

/* The stack names index.txt uses. */
#define TILES_STACK_BLOOD "tile_example"
#define TILES_STACK_ZEA   "zea/8"
#define TILES_STACK_USAF  "USAF/11"

struct tiles_tile {
    char    stack[TILES_STACK_LEN];  /* one of the three names above */
    int64_t x_steps, y_steps;        /* tile_x and tile_y; 0 for zea/8 and USAF/11 */
    int     planes;                  /* number of planes in the stack */
    double  z_min_um, z_max_um;      /* lowest and highest plane, absolute stage z in um */
};

struct tiles {
    int n;                           /* tiles in use: t[0] .. t[n-1], in tile-number order */
    struct tiles_tile t[TILES_MAX];
    char err[TILES_ERR_LEN];         /* message from the last failing call, "" otherwise */
};

/* Read index.txt at path and number its tiles. Returns a TILES_ code. */
int tiles_load(struct tiles *t, const char *path);

/* The tile number of (stack, x, y), or -1 if there is no such tile. */
int tiles_find(const struct tiles *t, const char *stack, int64_t x_steps, int64_t y_steps);

#endif /* CLEARSWEEP_TILES_H */

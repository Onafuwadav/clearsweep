/*
 * test_tiles.c: lib/tiles on the made-up index tests/fixtures/tiles/index.txt.
 *
 * Expected numbering, worked out from the fixture by hand (tests/fixtures/README.md):
 * blood tiles sorted by tile_y, then tile_x, as numbers:
 *   y = 800:  x = -4000 -> 0,  x = 500 -> 1,  x = 1000 -> 2
 *   y = 1000: x = -4000 -> 3,  x = 500 -> 4,  x = 1000 -> 5
 * then zea/8 -> 6, then USAF/11 -> 7 (USAF/11 comes first in the file).
 * Sorting as text would put "1000" before "800" and "-4000" < "1000" < "500", so a text sort
 * fails these checks.
 *
 * Run from the repository root (make test does).
 */
#include "test.h"
#include "../lib/tiles/tiles.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define FIXTURE "tests/fixtures/tiles/index.txt"

static struct tiles tl;   /* about 10 KB; kept off the stack */

static int near(double a, double b)
{
    return fabs(a - b) < 1e-9;
}

static int is(int i, const char *stack, long long x, long long y)
{
    return i < tl.n && strcmp(tl.t[i].stack, stack) == 0 && tl.t[i].x_steps == x &&
           tl.t[i].y_steps == y;
}

static void test_fixture(void)
{
    CHECK(tiles_load(&tl, FIXTURE) == TILES_OK);
    CHECK(tl.n == 8);
    CHECK(is(0, "tile_example", -4000, 800));
    CHECK(is(1, "tile_example", 500, 800));
    CHECK(is(2, "tile_example", 1000, 800));
    CHECK(is(3, "tile_example", -4000, 1000));
    CHECK(is(4, "tile_example", 500, 1000));
    CHECK(is(5, "tile_example", 1000, 1000));
    CHECK(is(6, "zea/8", 0, 0));
    CHECK(is(7, "USAF/11", 0, 0));

    /* Planes and z range, from the fixture's rows. */
    CHECK(tl.t[0].planes == 2 && near(tl.t[0].z_min_um, -83.1) && near(tl.t[0].z_max_um, -82.6));
    /* Tile 4 lists plane 1 before plane 0; the range is still -55.5 to -55.0. */
    CHECK(tl.t[4].planes == 2 && near(tl.t[4].z_min_um, -55.5) && near(tl.t[4].z_max_um, -55.0));
    CHECK(tl.t[6].planes == 3 && near(tl.t[6].z_min_um, 344.75) &&
          near(tl.t[6].z_max_um, 346.75));
    CHECK(tl.t[7].planes == 2 && near(tl.t[7].z_min_um, 56.7) && near(tl.t[7].z_max_um, 59.2));

    CHECK(tiles_find(&tl, "tile_example", 1000, 800) == 2);
    CHECK(tiles_find(&tl, "USAF/11", 0, 0) == 7);
    CHECK(tiles_find(&tl, "tile_example", 1000, 900) == -1);
}

/* Write text to a file under build/ and load it; return the TILES_ code. */
static int load_text(const char *text)
{
    const char *path = "build/test_tiles_index.txt";
    FILE *f = fopen(path, "w");
    if (!f)
        return 99;
    fputs(text, f);
    fclose(f);
    int rc = tiles_load(&tl, path);
    if (rc != TILES_OK)
        printf("  refused as expected: %s\n", tl.err);
    return rc;
}

static void test_refusals(void)
{
    CHECK(tiles_load(&tl, "build/no-such-index.txt") == TILES_EIO);
    /* Unknown stack. */
    CHECK(load_text("other 0 0 0 1 0.05 832 624 f.raw\n") == TILES_EFORMAT);
    /* Eight columns. */
    CHECK(load_text("zea/8 0 0 0 1 0.05 832 624\n") == TILES_EFORMAT);
    /* Ten columns. */
    CHECK(load_text("zea/8 0 0 0 1 0.05 832 624 f.raw extra\n") == TILES_EFORMAT);
    /* Not a number. */
    CHECK(load_text("zea/8 0 0 x 1 0.05 832 624 f.raw\n") == TILES_EFORMAT);
    CHECK(load_text("zea/8 0 0 0 1 nan 832 624 f.raw\n") == TILES_EFORMAT);
    /* The same plane twice. */
    CHECK(load_text("zea/8 0 0 0 1 0.05 832 624 a.raw\nzea/8 0 0 0 2 0.10 832 624 b.raw\n")
          == TILES_EFORMAT);
    /* zea/8 at two (tile_x, tile_y). */
    CHECK(load_text("zea/8 0 0 0 1 0.05 832 624 a.raw\nzea/8 1 0 1 2 0.10 832 624 b.raw\n")
          == TILES_EFORMAT);
    /* Only comments. */
    CHECK(load_text("# nothing\n") == TILES_EFORMAT);
    /* A refused file leaves no tiles. */
    CHECK(tl.n == 0);
    /* A good one-line file with a Windows line end. */
    CHECK(load_text("USAF/11 0 0 0 1134 56.7 832 624 f.raw\r\n") == TILES_OK);
    CHECK(tl.n == 1 && is(0, "USAF/11", 0, 0));
}

int main(void)
{
    test_fixture();
    test_refusals();
    return TEST_DONE();
}

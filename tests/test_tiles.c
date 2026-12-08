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

// The header convert.py writes now and the older one with method, source and path lines load
// the same tiles.
static void test_headers(void)
{
    static const char *rows =
        "# planes: 2\n"
        "# columns: stack tile_x tile_y plane z_steps z_um width height file\n"
        "zea/8 0 0 0 100 5.0000 832 624 zea/8/100.raw\n"
        "zea/8 0 0 1 120 6.0000 832 624 zea/8/120.raw\n";
    static const char *new_head =
        "# ClearSweep frame index, written by tools/convert.py\n"
        "# git_commit: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
        "# options: --um-per-step 0.05\n"
        "# um_per_step: 0.05\n"
        "# frame_format: 832x624 bytes, 8-bit grey, row by row from the top, no header\n";
    static const char *old_head =
        "# ClearSweep frame index, written by tools/convert.py\n"
        "# git_commit: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
        "# options: --raw /old/place/raw --out /old/place/frames --um-per-step 0.05\n"
        "# um_per_step: 0.05\n"
        "# frame_format: 832x624 bytes, 8-bit grey, row by row from the top, no header\n"
        "# method zea/8: OpenFlexure's own <z>_SD.jpeg -> grey, no resize\n"
        "# source zea/8: zea.zip 8/<z>_SD.jpeg\n";
    const char *heads[2] = { new_head, old_head };
    for (int i = 0; i < 2; i++) {
        char text[2048];
        snprintf(text, sizeof text, "%s%s", heads[i], rows);
        CHECK(load_text(text) == TILES_OK);
        CHECK(tl.n == 1 && is(0, "zea/8", 0, 0));
        CHECK(tl.t[0].planes == 2 && near(tl.t[0].z_min_um, 5.0) && near(tl.t[0].z_max_um, 6.0));
    }
}

int main(void)
{
    test_fixture();
    test_refusals();
    test_headers();
    return TEST_DONE();
}

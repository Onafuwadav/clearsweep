/*
 * test_scan.c: lib/scan, scand's order, decisions and progress file (task 13).
 *
 * Snake order on the made-up index tests/fixtures/tiles/index.txt (tile numbers in
 * tests/fixtures/README.md): row y = 800 holds tiles 0, 1, 2 in increasing x; row y = 1000
 * holds 3, 4, 5. Snake order: the first row forwards, the second backwards: 0 1 2 5 4 3.
 * tools/test_snake_order.py checks tools/neighbour_check.py's snake_order() against the same
 * list, so the two cannot drift apart.
 *
 * Run from the repository root (make test does). Writes only under build/test-scan/.
 */
#define _POSIX_C_SOURCE 200809L

#include "test.h"
#include "clearsweep.h"
#include "../lib/scan/scan.h"
#include "../lib/tiles/tiles.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define FIXTURE "tests/fixtures/tiles/index.txt"
#define WORK    "build/test-scan"

static struct tiles tl;

static void test_order(void)
{
    CHECK(tiles_load(&tl, FIXTURE) == TILES_OK);
    int out[TILES_MAX];
    int n = scan_snake_order(&tl, TILES_STACK_BLOOD, out, TILES_MAX);
    const int want[] = { 0, 1, 2, 5, 4, 3 };
    CHECK(n == 6);
    for (int i = 0; i < 6 && n == 6; i++)
        CHECK(out[i] == want[i]);
    n = scan_snake_order(&tl, TILES_STACK_ZEA, out, TILES_MAX);
    CHECK(n == 1 && out[0] == 6);
    n = scan_snake_order(&tl, TILES_STACK_USAF, out, TILES_MAX);
    CHECK(n == 1 && out[0] == 7);
    CHECK(scan_snake_order(&tl, "zea/9", out, TILES_MAX) == SCAN_EINVAL);
    CHECK(scan_snake_order(&tl, TILES_STACK_BLOOD, out, 5) == SCAN_EINVAL);   /* too small */
    CHECK(scan_snake_order(NULL, TILES_STACK_BLOOD, out, 6) == SCAN_EINVAL);

    /* A grid with an odd third row: 3 rows of 2, rows by y. */
    struct tiles g;
    memset(&g, 0, sizeof g);
    long long xy[][2] = { { 0, 0 }, { 10, 0 }, { 0, 5 }, { 10, 5 }, { 0, 9 }, { 10, 9 } };
    for (int i = 0; i < 6; i++) {
        strcpy(g.t[i].stack, TILES_STACK_BLOOD);
        g.t[i].x_steps = xy[i][0];
        g.t[i].y_steps = xy[i][1];
    }
    strcpy(g.t[6].stack, TILES_STACK_ZEA);
    g.n = 7;
    n = scan_snake_order(&g, TILES_STACK_BLOOD, out, TILES_MAX);
    const int want3[] = { 0, 1, 3, 2, 4, 5 };
    CHECK(n == 6);
    for (int i = 0; i < 6 && n == 6; i++)
        CHECK(out[i] == want3[i]);
}

static void test_decide(void)
{
    /* OK always finishes the tile. */
    CHECK(scan_decide(CS_AF_OK, 1, 0) == SCAN_DONE);
    CHECK(scan_decide(CS_AF_OK, 0, 1) == SCAN_DONE);
    /* LOW_SIGNAL flags it. */
    CHECK(scan_decide(CS_AF_LOW_SIGNAL, 1, 0) == SCAN_FLAGGED);
    CHECK(scan_decide(CS_AF_LOW_SIGNAL, 0, 0) == SCAN_FLAGGED);
    /* EDGE: a blood tile is flagged at once; zea or USAF retries once, then flags. */
    CHECK(scan_decide(CS_AF_EDGE, 1, 0) == SCAN_FLAGGED);
    CHECK(scan_decide(CS_AF_EDGE, 0, 0) == SCAN_EDGE_RETRY);
    CHECK(scan_decide(CS_AF_EDGE, 0, 1) == SCAN_FLAGGED);
    /* CAMERA_FAULT repeats the tile, also after an EDGE retry. */
    CHECK(scan_decide(CS_AF_CAMERA_FAULT, 1, 0) == SCAN_FAULT_REPEAT);
    CHECK(scan_decide(CS_AF_CAMERA_FAULT, 0, 1) == SCAN_FAULT_REPEAT);
    /* ERROR and unknown statuses stop the scan. */
    CHECK(scan_decide(CS_AF_ERROR, 1, 0) == SCAN_STOP);
    CHECK(scan_decide(99, 1, 0) == SCAN_STOP);

    CHECK(strcmp(scan_tile_result_name(SCAN_DONE), "done") == 0);
    CHECK(strcmp(scan_tile_result_name(SCAN_FLAGGED), "flagged") == 0);
    CHECK(strcmp(scan_tile_result_name(SCAN_EDGE_RETRY), "retry") == 0);
    CHECK(strcmp(scan_tile_result_name(SCAN_FAULT_REPEAT), "retry") == 0);
    CHECK(scan_tile_result_name(SCAN_STOP) == NULL);
}

/*
 * Drift tracking's offset rule (task 24; docs/notes/decisions.md, "Drift tracking (m24)").
 * Hand-worked values, all exact in binary, so == is safe: a blood tile's stack runs from
 * -85.75 to -81.75 um (9 planes, 0.5 um apart), so its middle is -83.75 and its half-range is
 * 2.0 um, the cap.
 */
static void test_offset(void)
{
    const double mid = -83.75, half = 2.0;
    double o = 99;

    /* The first tile: nothing before it, so 0, whatever prev_offset holds. */
    CHECK(scan_next_offset(0.0, SCAN_PREV_NONE, 0.0, 0.0, half, &o) == SCAN_OFFSET_ZERO);
    CHECK(o == 0.0);

    /* OK then OK: tile 1 peaked at -82.5, 1.25 um above its middle -83.75, so tile 2 is
     * centred 1.25 um above its own middle. Tile 2 (middle -90.0) peaked at -89.5: 0.5. The
     * previous offset plays no part: the new one is the last peak minus the last middle. */
    CHECK(scan_next_offset(0.0, CS_AF_OK, -82.5, mid, half, &o) == SCAN_OFFSET_CARRIED);
    CHECK(o == 1.25);
    CHECK(scan_next_offset(1.25, CS_AF_OK, -89.5, -90.0, half, &o) == SCAN_OFFSET_CARRIED);
    CHECK(o == 0.5);
    /* Below the middle: -84.5 - -83.75 = -0.75. */
    CHECK(scan_next_offset(0.5, CS_AF_OK, -84.5, mid, half, &o) == SCAN_OFFSET_CARRIED);
    CHECK(o == -0.75);

    /* Each result that is not OK sets it back to 0, even with a peak value given (focusd
     * sends a peak only with OK; a stale one must not be used). */
    const int not_ok[] = { CS_AF_EDGE, CS_AF_LOW_SIGNAL, CS_AF_CAMERA_FAULT, CS_AF_BUSY,
                           CS_AF_ERROR, SCAN_PREV_CALL_FAILED, 99 };
    for (size_t i = 0; i < sizeof not_ok / sizeof not_ok[0]; i++) {
        o = 99;
        CHECK(scan_next_offset(1.25, not_ok[i], -82.5, mid, half, &o) == SCAN_OFFSET_ZERO);
        CHECK(o == 0.0);
    }

    /* A fault repeat (or an EDGE retry) of the same tile keeps the offset the tile started
     * with: tile k started with 1.25, got CAMERA_FAULT; its repeat is centred with 1.25 again,
     * not 0 (the fault does not reset it for the same tile)... */
    CHECK(scan_next_offset(1.25, SCAN_PREV_SAME_TILE, 0.0, 0.0, half, &o) == SCAN_OFFSET_KEPT);
    CHECK(o == 1.25);
    CHECK(scan_next_offset(-0.75, SCAN_PREV_SAME_TILE, -80.0, mid, half, &o) == SCAN_OFFSET_KEPT);
    CHECK(o == -0.75);
    /* ...and the tile after it follows the repeat's own result: OK at -83.25 gives 0.5; a
     * second CAMERA_FAULT (the scan would stop, but the rule) gives 0. */
    CHECK(scan_next_offset(1.25, CS_AF_OK, -83.25, mid, half, &o) == SCAN_OFFSET_CARRIED);
    CHECK(o == 0.5);
    CHECK(scan_next_offset(1.25, CS_AF_CAMERA_FAULT, -83.25, mid, half, &o) == SCAN_OFFSET_ZERO);
    CHECK(o == 0.0);

    /* The size cap: half this tile's stack range, 2.0 um. Exactly 2.0 is kept (not "more
     * than"); 2.25 and -2.25 are reset to 0 and reported, so scand logs offset_reset. */
    CHECK(scan_next_offset(0.0, CS_AF_OK, -81.75, mid, half, &o) == SCAN_OFFSET_CARRIED);
    CHECK(o == 2.0);
    CHECK(scan_next_offset(0.0, CS_AF_OK, -85.75, mid, half, &o) == SCAN_OFFSET_CARRIED);
    CHECK(o == -2.0);
    o = 99;
    CHECK(scan_next_offset(0.0, CS_AF_OK, -81.5, mid, half, &o) == SCAN_OFFSET_RESET_SIZE);
    CHECK(o == 0.0);
    o = 99;
    CHECK(scan_next_offset(0.0, CS_AF_OK, -86.0, mid, half, &o) == SCAN_OFFSET_RESET_SIZE);
    CHECK(o == 0.0);
    /* The cap is THIS tile's half-range: the same 2.25 fits a tile with a 5 um stack
     * (half-range 2.5). */
    CHECK(scan_next_offset(0.0, CS_AF_OK, -81.5, mid, 2.5, &o) == SCAN_OFFSET_CARRIED);
    CHECK(o == 2.25);

    /* A resume: scand has just started again, so the offset carried before the restart is
     * gone; SCAN_PREV_NONE gives 0 whatever the previous offset was. */
    o = 99;
    CHECK(scan_next_offset(1.25, SCAN_PREV_NONE, -82.5, mid, half, &o) == SCAN_OFFSET_ZERO);
    CHECK(o == 0.0);

    /* A peak or middle that is not a number is not OK: 0. NULL out: nothing written. */
    CHECK(scan_next_offset(0.0, CS_AF_OK, NAN, mid, half, &o) == SCAN_OFFSET_ZERO);
    CHECK(o == 0.0);
    CHECK(scan_next_offset(0.0, CS_AF_OK, -82.5, mid, half, NULL) == SCAN_OFFSET_CARRIED);
}

static struct scan_progress example(void)
{
    struct scan_progress p;
    memset(&p, 0, sizeof p);
    strcpy(p.config_file, "m5-crash-r1.conf");
    p.config_hash = UINT64_C(0x0123456789abcdef);
    p.seed = 1001;
    strcpy(p.stack, "tile_example");
    strcpy(p.method, "clearsweep");
    p.tiles = 20;
    p.next_pos = 7;
    return p;
}

static void test_progress(void)
{
    struct scan_progress p = example(), q;
    char buf[1024], err[SCAN_ERR_LEN];
    CHECK(scan_progress_format(&p, buf, sizeof buf) == SCAN_OK);
    const char *want =
        "# scand progress: written by scand (temporary file, fsync, rename)\n"
        "config_file m5-crash-r1.conf\n"
        "config_hash 0123456789abcdef\n"
        "seed 1001\n"
        "stack tile_example\n"
        "method clearsweep\n"
        "tiles 20\n"
        "next_pos 7\n";
    CHECK(strcmp(buf, want) == 0);
    CHECK(scan_progress_parse(&q, buf, err, sizeof err) == SCAN_OK);
    CHECK(memcmp(&p, &q, sizeof p) == 0);
    CHECK(scan_progress_same_scan(&p, &q));

    /* The same scan whatever next_pos says; any of the six fields differing is another scan. */
    q.next_pos = 21;
    CHECK(scan_progress_same_scan(&p, &q));
    q = p; q.seed = 1002;                    CHECK(!scan_progress_same_scan(&p, &q));
    q = p; q.config_hash ^= 1;               CHECK(!scan_progress_same_scan(&p, &q));
    q = p; strcpy(q.config_file, "x.conf");  CHECK(!scan_progress_same_scan(&p, &q));
    q = p; strcpy(q.stack, "zea/8");         CHECK(!scan_progress_same_scan(&p, &q));
    q = p; strcpy(q.method, "stopgo");       CHECK(!scan_progress_same_scan(&p, &q));
    q = p; q.tiles = 19;                     CHECK(!scan_progress_same_scan(&p, &q));

    /* Complete: next_pos = tiles + 1 is allowed; beyond it is not. */
    q = p; q.next_pos = 21;
    CHECK(scan_progress_format(&q, buf, sizeof buf) == SCAN_OK);
    q.next_pos = 22;
    CHECK(scan_progress_format(&q, buf, sizeof buf) == SCAN_EINVAL);
    q = p; q.next_pos = 0;
    CHECK(scan_progress_format(&q, buf, sizeof buf) == SCAN_EINVAL);
    q = p; strcpy(q.config_file, "a b.conf");
    CHECK(scan_progress_format(&q, buf, sizeof buf) == SCAN_EINVAL);
    CHECK(scan_progress_format(&p, buf, 40) == SCAN_EINVAL);   /* buffer too small */

    /* Broken files are refused, naming the problem. */
    struct { const char *text, *msg; } bad[] = {
        { "", "empty" },
        { "hello\n", "not a scand progress file" },
        { "# scand progress: written by scand (temporary file, fsync, rename)\n"
          "config_file a.conf\n", "config_hash is missing" },
        { "# scand progress: written by scand (temporary file, fsync, rename)\n"
          "config_hash 0123456789abcdef\n", "where config_file was expected" },
        { "# scand progress: written by scand (temporary file, fsync, rename)\n"
          "config_file a.conf\nconfig_hash 12\n", "bad value for config_hash" },
        { "# scand progress: written by scand (temporary file, fsync, rename)\n"
          "config_file a.conf\nconfig_hash 0123456789abcdef\nseed -1\n", "bad value for seed" },
        { "# scand progress: written by scand (temporary file, fsync, rename)\n"
          "config_file a.conf\nconfig_hash 0123456789abcdef\nseed 1\nstack tile_example\n"
          "method clearsweep\ntiles 20\nnext_pos 22\n", "out of range" },
        { "# scand progress: written by scand (temporary file, fsync, rename)\n"
          "config_file a.conf\nconfig_hash 0123456789abcdef\nseed 1\nstack tile_example\n"
          "method clearsweep\ntiles 20\nnext_pos 2\nextra 1\n", "the end of the file" },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err[0] = '\0';
        int rc = scan_progress_parse(&q, bad[i].text, err, sizeof err);
        CHECK(rc == SCAN_EFORMAT && strstr(err, bad[i].msg) != NULL);
        if (rc != SCAN_EFORMAT || !strstr(err, bad[i].msg))
            fprintf(stderr, "  bad progress %zu: got \"%s\"\n", i, err);
    }
}

static long read_all(const char *path, char *buf, size_t size)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
    return (long)n;
}

static void test_save(void)
{
    mkdir("build", 0755);
    mkdir(WORK, 0755);
    const char *path = WORK "/progress.txt";
    remove(path);
    char err[SCAN_ERR_LEN], buf[256];
    CHECK(scan_save_atomic(path, "one\n", 4, err, sizeof err) == SCAN_OK);
    CHECK(read_all(path, buf, sizeof buf) == 4 && strcmp(buf, "one\n") == 0);
    CHECK(scan_save_atomic(path, "second\n", 7, err, sizeof err) == SCAN_OK);
    CHECK(read_all(path, buf, sizeof buf) == 7 && strcmp(buf, "second\n") == 0);
    struct stat st;
    CHECK(stat(WORK "/progress.txt.tmp", &st) != 0);   /* no temporary file left */
    /* A folder that does not exist: refused, and nothing changes. */
    CHECK(scan_save_atomic(WORK "/no-such-folder/p.txt", "x", 1, err, sizeof err) == SCAN_EIO);
    CHECK(strstr(err, "cannot create") != NULL);
    CHECK(read_all(path, buf, sizeof buf) == 7);
    remove(path);
}

int main(void)
{
    test_order();
    test_decide();
    test_offset();
    test_progress();
    test_save();
    return TEST_DONE();
}

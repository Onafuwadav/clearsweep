/*
 * test_store.c: lib/store, the shared frame store's loader, checker and nearest-plane lookup.
 * Run from the repo folder (as `make test` does). Writes a made-up frames folder, with tiny
 * 4 x 3 frames, under build/test-store/ (emptied first), so no data file is needed.
 *
 * The made-up index (same columns as tools/convert.py's), and the tile numbers lib/tiles gives
 * it (blood tiles by y then x, then zea/8, then USAF/11):
 *   tile 0: tile_example (-4000, 800), planes 2, 0, 1 at z -82.0, -83.0, -82.5 (listed out of
 *           order, so the loader must sort them: slots by z are planes 0, 1, 2)
 *   tile 1: tile_example (500, 800), planes 0, 1 at z -60.0, -59.5
 *   tile 2: zea/8 (0, 0), planes 0, 1 at z 10.0, 30.0
 *   tile 3: USAF/11 (0, 0), plane 0 at z 56.7
 * Every pixel of a frame holds 16 x tile + plane + 1, so a slot's bytes show which plane it is.
 */
#include "test.h"
#include "../lib/store/store.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define DIR "build/test-store"
#define W 4
#define H 3

static struct store_plan plan;

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); exit(2); }
    fputs(text, f);
    fclose(f);
}

/* A frame file of n bytes, every byte = value. */
static void write_frame(const char *rel, int value, size_t n)
{
    char path[256], dir[256];
    snprintf(path, sizeof path, DIR "/frames/%s", rel);
    snprintf(dir, sizeof dir, "%s", path);
    for (char *p = dir + strlen(DIR "/frames/"); *p; p++)
        if (*p == '/') { *p = '\0'; mkdir(dir, 0755); *p = '/'; }
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    for (size_t i = 0; i < n; i++)
        fputc(value, f);
    fclose(f);
}

static const char *INDEX =
    "# made-up index for tests/test_store.c\n"
    "tile_example -4000 800 2 -1640 -82.0000 4 3 tile_example/-4000_800/-1640.raw\n"
    "tile_example -4000 800 0 -1660 -83.0000 4 3 tile_example/-4000_800/-1660.raw\n"
    "tile_example -4000 800 1 -1650 -82.5000 4 3 tile_example/-4000_800/-1650.raw\n"
    "tile_example 500 800 0 -1200 -60.0000 4 3 tile_example/500_800/-1200.raw\n"
    "tile_example 500 800 1 -1190 -59.5000 4 3 tile_example/500_800/-1190.raw\n"
    "zea/8 0 0 0 200 10.0000 4 3 zea/8/200.raw\n"
    "zea/8 0 0 1 600 30.0000 4 3 zea/8/600.raw\n"
    "USAF/11 0 0 0 1134 56.7000 4 3 USAF/11/1134.raw\n";

static void make_frames(void)
{
    if (system("rm -rf " DIR " && mkdir -p " DIR "/frames") != 0) exit(2);
    write_text(DIR "/frames/index.txt", INDEX);
    write_frame("tile_example/-4000_800/-1660.raw", 16 * 0 + 0 + 1, W * H);
    write_frame("tile_example/-4000_800/-1650.raw", 16 * 0 + 1 + 1, W * H);
    write_frame("tile_example/-4000_800/-1640.raw", 16 * 0 + 2 + 1, W * H);
    write_frame("tile_example/500_800/-1200.raw", 16 * 1 + 0 + 1, W * H);
    write_frame("tile_example/500_800/-1190.raw", 16 * 1 + 1 + 1, W * H);
    write_frame("zea/8/200.raw", 16 * 2 + 0 + 1, W * H);
    write_frame("zea/8/600.raw", 16 * 2 + 1 + 1, W * H);
    write_frame("USAF/11/1134.raw", 16 * 3 + 0 + 1, W * H);
}

/* Load with stacks.conf text conf; returns the STORE_ code. */
static int plan_with(const char *conf)
{
    write_text(DIR "/stacks.conf", conf);
    return store_plan_load(&plan, DIR "/frames", DIR "/stacks.conf");
}

static int all_bytes(const uint8_t *p, size_t n, int v)
{
    for (size_t i = 0; i < n; i++)
        if (p[i] != v) return 0;
    return 1;
}

static void test_good_store(void)
{
    /* Tile 0 and all of zea/8, with a comment, a blank line and tabs. */
    int rc = plan_with("# test stacks\n\ntile_example -4000 800   # one blood tile\n"
                       "\tzea/8\n");
    if (rc != STORE_OK) fprintf(stderr, "plan: %s\n", plan.err);
    CHECK(rc == STORE_OK);
    const struct cs_store_header *h = &plan.h;
    CHECK(h->magic == CS_STORE_MAGIC);
    CHECK(h->version == CS_STORE_VERSION);
    CHECK(h->ready == 0);
    CHECK(h->frame_count == 5);          /* 3 planes of tile 0, 2 of zea/8 */
    CHECK(h->tile_count == 4);           /* every tile of the index is numbered */
    CHECK(h->width == W && h->height == H && h->frame_bytes == W * H);
    /* The header is 64 + 24 x 128 + 16 x 2048 = 35,904 bytes; rounded up to a page, 36,864. */
    CHECK(h->frames_offset == 36864);
    CHECK(store_frames_offset() == 36864);
    CHECK(h->total_bytes == 36864 + 5 * 12);
    /* Tile 0: slots 0..2, by z: -83.0 (plane 0), -82.5 (plane 1), -82.0 (plane 2). */
    CHECK(h->tiles[0].first_slot == 0 && h->tiles[0].planes == 3);
    CHECK(h->tiles[0].z_min_um == -83.0 && h->tiles[0].z_max_um == -82.0);
    CHECK(h->frames[0].tile == 0 && h->frames[0].plane == 0 && h->frames[0].z_um == -83.0);
    CHECK(h->frames[1].tile == 0 && h->frames[1].plane == 1 && h->frames[1].z_um == -82.5);
    CHECK(h->frames[2].tile == 0 && h->frames[2].plane == 2 && h->frames[2].z_um == -82.0);
    CHECK(h->tiles[1].planes == 0);      /* (500, 800) not listed */
    /* zea/8 is tile 2: slots 3..4. */
    CHECK(h->tiles[2].first_slot == 3 && h->tiles[2].planes == 2);
    CHECK(h->frames[3].tile == 2 && h->frames[3].plane == 0 && h->frames[3].z_um == 10.0);
    CHECK(h->frames[4].tile == 2 && h->frames[4].plane == 1 && h->frames[4].z_um == 30.0);
    CHECK(h->tiles[3].planes == 0);      /* USAF/11 not listed */

    size_t len = (size_t)h->total_bytes;
    void *base = calloc(1, len);
    rc = store_fill(&plan, base, len);
    if (rc != STORE_OK) fprintf(stderr, "fill: %s\n", plan.err);
    CHECK(rc == STORE_OK);
    const struct cs_store_header *s = base;
    CHECK(s->ready == 1);
    char err[STORE_ERR_LEN];
    CHECK(store_check(base, len, err, sizeof err) == STORE_OK);
    /* Each slot's bytes: 16 x tile + plane + 1. */
    CHECK(all_bytes(store_pixels(base, 0), W * H, 1));
    CHECK(all_bytes(store_pixels(base, 1), W * H, 2));
    CHECK(all_bytes(store_pixels(base, 2), W * H, 3));
    CHECK(all_bytes(store_pixels(base, 3), W * H, 33));
    CHECK(all_bytes(store_pixels(base, 4), W * H, 34));

    /* Nearest plane in tile 0 (planes -83.0, -82.5, -82.0). */
    int slot = -1, oos = -1;
    CHECK(store_nearest(s, 0, -82.5, &slot, &oos) == STORE_OK && slot == 1 && oos == 0);
    CHECK(store_nearest(s, 0, -82.6, &slot, &oos) == STORE_OK && slot == 1 && oos == 0);
    CHECK(store_nearest(s, 0, -82.2, &slot, &oos) == STORE_OK && slot == 2 && oos == 0);
    /* Exactly half way between -83.0 and -82.5 (-82.75: both are 0.25 away, exactly, in
     * binary): the lower plane. */
    CHECK(store_nearest(s, 0, -82.75, &slot, &oos) == STORE_OK && slot == 0 && oos == 0);
    /* On the edge planes: inside. Beyond them: the edge plane, out of stack. */
    CHECK(store_nearest(s, 0, -83.0, &slot, &oos) == STORE_OK && slot == 0 && oos == 0);
    CHECK(store_nearest(s, 0, -82.0, &slot, &oos) == STORE_OK && slot == 2 && oos == 0);
    CHECK(store_nearest(s, 0, -90.0, &slot, &oos) == STORE_OK && slot == 0 && oos == 1);
    CHECK(store_nearest(s, 0, -81.99, &slot, &oos) == STORE_OK && slot == 2 && oos == 1);
    /* zea/8 (10, 30): 19.9 -> 10, 20 (half way) -> 10, 20.1 -> 30. */
    CHECK(store_nearest(s, 2, 19.9, &slot, &oos) == STORE_OK && slot == 3 && oos == 0);
    CHECK(store_nearest(s, 2, 20.0, &slot, &oos) == STORE_OK && slot == 3 && oos == 0);
    CHECK(store_nearest(s, 2, 20.1, &slot, &oos) == STORE_OK && slot == 4 && oos == 0);
    /* Tiles not in the store, or not tiles at all; a z that is not a number. */
    CHECK(store_nearest(s, 1, -60.0, &slot, &oos) == STORE_ENOTILE);
    CHECK(store_nearest(s, 3, 56.7, &slot, &oos) == STORE_ENOTILE);
    CHECK(store_nearest(s, 4, 0.0, &slot, &oos) == STORE_ENOTILE);
    CHECK(store_nearest(s, -1, 0.0, &slot, &oos) == STORE_ENOTILE);
    CHECK(store_nearest(s, 0, NAN, &slot, &oos) == STORE_EINVAL);

    /* store_check refusals, each on a copy. */
    void *bad = malloc(len);
    memcpy(bad, base, len);
    ((struct cs_store_header *)bad)->ready = 0;
    CHECK(store_check(bad, len, err, sizeof err) == STORE_ENOTREADY);
    CHECK(strstr(err, "ready") != NULL);
    memcpy(bad, base, len);
    ((struct cs_store_header *)bad)->magic ^= 1;
    CHECK(store_check(bad, len, err, sizeof err) == STORE_EBADSTORE);
    memcpy(bad, base, len);
    ((struct cs_store_header *)bad)->version = 2;
    CHECK(store_check(bad, len, err, sizeof err) == STORE_EBADSTORE);
    CHECK(store_check(base, len - 1, err, sizeof err) == STORE_EBADSTORE);   /* too short */
    CHECK(store_check(base, 100, err, sizeof err) == STORE_EBADSTORE);       /* < header */
    memcpy(bad, base, len);
    ((struct cs_store_header *)bad)->frames[1].z_um = -84.0;   /* out of order */
    CHECK(store_check(bad, len, err, sizeof err) == STORE_EBADSTORE);
    memcpy(bad, base, len);
    ((struct cs_store_header *)bad)->frames[4].tile = 0;       /* names another tile */
    CHECK(store_check(bad, len, err, sizeof err) == STORE_EBADSTORE);
    memcpy(bad, base, len);
    ((struct cs_store_header *)bad)->tiles[2].planes = 3;      /* slots past the end */
    CHECK(store_check(bad, len, err, sizeof err) == STORE_EBADSTORE);
    memcpy(bad, base, len);
    ((struct cs_store_header *)bad)->tiles[0].z_max_um = -81.0;
    CHECK(store_check(bad, len, err, sizeof err) == STORE_EBADSTORE);
    memcpy(bad, base, len);
    ((struct cs_store_header *)bad)->frame_bytes = 13;
    CHECK(store_check(bad, len, err, sizeof err) == STORE_EBADSTORE);
    CHECK(store_check(NULL, len, err, sizeof err) == STORE_EINVAL);
    free(bad);

    /* A buffer smaller than the store is refused before anything is written. */
    CHECK(store_fill(&plan, base, len - 1) == STORE_EINVAL);
    free(base);
}

static void test_whole_stack_and_hash(void)
{
    /* "tile_example" alone: both blood tiles, 5 planes. */
    CHECK(plan_with("tile_example\n") == STORE_OK);
    CHECK(plan.h.frame_count == 5);
    CHECK(plan.h.tiles[0].planes == 3 && plan.h.tiles[1].planes == 2);
    CHECK(plan.h.tiles[1].first_slot == 3);
    uint64_t hash1 = plan.h.source_hash;
    /* The same files again: the same hash. A different stacks.conf (even only a comment):
     * a different hash. */
    CHECK(plan_with("tile_example\n") == STORE_OK && plan.h.source_hash == hash1);
    CHECK(plan_with("tile_example\n# changed\n") == STORE_OK && plan.h.source_hash != hash1);
    /* All three stacks: 8 planes, tile 3 is USAF/11 at slot 7. */
    CHECK(plan_with("tile_example\nzea/8\nUSAF/11\n") == STORE_OK);
    CHECK(plan.h.frame_count == 8 && plan.h.tiles[3].first_slot == 7 &&
          plan.h.tiles[3].planes == 1);
}

static void test_refusals(void)
{
    /* stacks.conf mistakes, each naming the line. */
    CHECK(plan_with("tile_example\nzea/9\n") == STORE_EFORMAT && strstr(plan.err, ":2:"));
    CHECK(plan_with("tile_example 1 2\n") == STORE_EFORMAT && strstr(plan.err, "no tile"));
    CHECK(plan_with("tile_example\ntile_example 500 800\n") == STORE_EFORMAT &&
          strstr(plan.err, "already listed on line 1"));
    CHECK(plan_with("zea/8\nzea/8\n") == STORE_EFORMAT);
    CHECK(plan_with("tile_example 500\n") == STORE_EFORMAT);
    CHECK(plan_with("tile_example 500 800 9\n") == STORE_EFORMAT);
    CHECK(plan_with("tile_example 5x0 800\n") == STORE_EFORMAT);
    CHECK(plan_with("# nothing\n\n") == STORE_EFORMAT && strstr(plan.err, "lists no stack"));
    CHECK(store_plan_load(&plan, DIR "/frames", DIR "/no-such.conf") == STORE_EIO);
    CHECK(store_plan_load(&plan, DIR "/no-such-folder", DIR "/stacks.conf") == STORE_EIO);

    /* index.txt mistakes. A stack whose tiles all differ in size from the rest; two planes of
     * one tile at the same z; a frame file outside the folder. */
    write_text(DIR "/frames/index.txt",
               "tile_example 1 1 0 0 1.0 4 3 a.raw\ntile_example 1 1 1 1 1.5 5 3 b.raw\n");
    CHECK(plan_with("tile_example\n") == STORE_EFORMAT && strstr(plan.err, "one size"));
    write_text(DIR "/frames/index.txt",
               "tile_example 1 1 0 0 1.0 4 3 a.raw\ntile_example 1 1 1 1 1.0 4 3 b.raw\n");
    CHECK(plan_with("tile_example\n") == STORE_EFORMAT && strstr(plan.err, "same z"));
    write_text(DIR "/frames/index.txt", "tile_example 1 1 0 0 1.0 4 3 ../a.raw\n");
    CHECK(plan_with("tile_example\n") == STORE_EFORMAT);
    write_text(DIR "/frames/index.txt", "tile_example 1 1 0 0 1.0 4 3 /etc/a.raw\n");
    CHECK(plan_with("tile_example\n") == STORE_EFORMAT);

    /* Frame files with the wrong size, or missing: refused, and the ready flag stays 0. */
    write_text(DIR "/frames/index.txt", INDEX);
    write_frame("USAF/11/1134.raw", 49, W * H - 1);
    CHECK(plan_with("USAF/11\n") == STORE_OK);
    size_t len = (size_t)plan.h.total_bytes;
    void *base = calloc(1, len);
    CHECK(store_fill(&plan, base, len) == STORE_EIO && strstr(plan.err, "fewer"));
    CHECK(((struct cs_store_header *)base)->ready == 0);
    char err[STORE_ERR_LEN];
    CHECK(store_check(base, len, err, sizeof err) == STORE_ENOTREADY);
    write_frame("USAF/11/1134.raw", 49, W * H + 1);
    CHECK(store_fill(&plan, base, len) == STORE_EIO && strstr(plan.err, "more"));
    remove(DIR "/frames/USAF/11/1134.raw");
    CHECK(store_fill(&plan, base, len) == STORE_EIO && strstr(plan.err, "cannot open"));
    CHECK(((struct cs_store_header *)base)->ready == 0);
    free(base);
}

int main(void)
{
    make_frames();
    test_good_store();
    test_whole_stack_and_hash();
    test_refusals();
    /* FNV-1a of "a" is 0xaf63dc4c8601ec8c (the published test value). */
    CHECK(store_fnv1a(STORE_FNV_START, "a", 1) == UINT64_C(0xaf63dc4c8601ec8c));
    return TEST_DONE();
}

/*
 * store.c: build, check and read the shared frame store. See store.h for the rules.
 * No QNX calls; builds and is tested on the Ubuntu host.
 */
#include "store.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../tiles/tiles.h"

_Static_assert(CS_STORE_TILES_MAX == TILES_MAX, "the store's tile table must fit every tile");

#define LINE_LEN 1024
#define NCOLS 9

static int fail(char *err, size_t len, int code, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, len, fmt, ap);
    va_end(ap);
    return code;
}
#define PFAIL(p, code, ...) fail((p)->err, sizeof (p)->err, (code), __VA_ARGS__)

uint64_t store_fnv1a(uint64_t h, const void *data, size_t n)
{
    const unsigned char *b = data;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= UINT64_C(0x100000001b3);   /* the FNV 64-bit prime */
    }
    return h;
}

uint64_t store_frames_offset(void)
{
    uint64_t n = sizeof(struct cs_store_header);
    return (n + CS_STORE_PAGE - 1) / CS_STORE_PAGE * CS_STORE_PAGE;
}

/* Hash a whole file into *h. Returns 0, or -1 if it cannot be read. */
static int hash_file(const char *path, uint64_t *h)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    unsigned char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        *h = store_fnv1a(*h, buf, n);
    int bad = ferror(f);
    fclose(f);
    return bad ? -1 : 0;
}

/* Whole decimal number, the whole text, fits in int64_t. */
static int parse_i64(const char *s, int64_t *out)
{
    if (*s == '\0')
        return -1;
    char *end;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if (errno != 0 || *end != '\0')
        return -1;
    *out = (int64_t)v;
    return 0;
}

/* Split s in place into words separated by spaces or tabs. Returns the number of words, or
 * max + 1 if there are more than max. */
static int split_words(char *s, char **w, int max)
{
    int n = 0;
    for (;;) {
        while (*s == ' ' || *s == '\t')
            s++;
        if (*s == '\0')
            return n;
        if (n == max)
            return max + 1;
        w[n++] = s;
        while (*s != '\0' && *s != ' ' && *s != '\t')
            s++;
        if (*s != '\0')
            *s++ = '\0';
    }
}

/* Read one line; strip '\n' and '\r'. Returns 1 for a line, 0 at the end, -1 if too long. */
static int read_line(FILE *f, char *line, size_t size)
{
    if (!fgets(line, (int)size, f))
        return 0;
    size_t len = strlen(line);
    if (len > 0 && line[len - 1] == '\n')
        line[--len] = '\0';
    else if (!feof(f))
        return -1;
    if (len > 0 && line[len - 1] == '\r')
        line[--len] = '\0';
    return 1;
}

/* ---- planning ---------------------------------------------------------------------------- */

static struct tiles tiles;               /* lib/tiles' numbering of the whole index */
static int listed_line[TILES_MAX];       /* stacks.conf line that listed each tile; 0 = not */

struct entry {
    int    tile, plane, width, height;
    double z_um;
    char   file[STORE_PATH_LEN / 4];
};
static struct entry entries[CS_STORE_FRAMES_MAX];

static int entry_order(const void *pa, const void *pb)
{
    const struct entry *a = pa, *b = pb;
    if (a->tile != b->tile)
        return a->tile < b->tile ? -1 : 1;
    if (a->z_um != b->z_um)
        return a->z_um < b->z_um ? -1 : 1;
    return 0;
}

/* Mark tile i as listed on line ln; refuses a second listing. */
static int list_tile(struct store_plan *p, const char *conf, int ln, int i)
{
    if (listed_line[i])
        return PFAIL(p, STORE_EFORMAT, "%s:%d: %s %lld_%lld is already listed on line %d",
                     conf, ln, tiles.t[i].stack, (long long)tiles.t[i].x_steps,
                     (long long)tiles.t[i].y_steps, listed_line[i]);
    listed_line[i] = ln;
    return STORE_OK;
}

static int read_stacks_conf(struct store_plan *p, const char *conf)
{
    FILE *f = fopen(conf, "r");
    if (!f)
        return PFAIL(p, STORE_EIO, "%s: cannot open: %s", conf, strerror(errno));
    char line[LINE_LEN];
    int ln = 0, rc = STORE_OK, any = 0, r;
    while (rc == STORE_OK && (r = read_line(f, line, sizeof line)) != 0) {
        ln++;
        if (r < 0) {
            rc = PFAIL(p, STORE_ETOOBIG, "%s:%d: line too long", conf, ln);
            break;
        }
        char *hash = strchr(line, '#');
        if (hash)
            *hash = '\0';
        char *w[3];
        int n = split_words(line, w, 3);
        if (n == 0)
            continue;
        if (n != 1 && n != 3) {
            rc = PFAIL(p, STORE_EFORMAT, "%s:%d: expected \"<stack>\" or \"<stack> <tile_x> "
                       "<tile_y>\"", conf, ln);
            break;
        }
        if (strcmp(w[0], TILES_STACK_BLOOD) != 0 && strcmp(w[0], TILES_STACK_ZEA) != 0 &&
            strcmp(w[0], TILES_STACK_USAF) != 0) {
            rc = PFAIL(p, STORE_EFORMAT, "%s:%d: unknown stack '%s' (expected %s, %s or %s)",
                       conf, ln, w[0], TILES_STACK_BLOOD, TILES_STACK_ZEA, TILES_STACK_USAF);
            break;
        }
        if (n == 1) {
            int found = 0;
            for (int i = 0; i < tiles.n && rc == STORE_OK; i++)
                if (strcmp(tiles.t[i].stack, w[0]) == 0) {
                    found = 1;
                    rc = list_tile(p, conf, ln, i);
                }
            if (rc == STORE_OK && !found)
                rc = PFAIL(p, STORE_EFORMAT, "%s:%d: index.txt has no tile of %s", conf, ln,
                           w[0]);
        } else {
            int64_t x, y;
            if (parse_i64(w[1], &x) || parse_i64(w[2], &y)) {
                rc = PFAIL(p, STORE_EFORMAT, "%s:%d: tile_x and tile_y must be whole numbers",
                           conf, ln);
                break;
            }
            int i = tiles_find(&tiles, w[0], x, y);
            if (i < 0)
                rc = PFAIL(p, STORE_EFORMAT, "%s:%d: index.txt has no tile %s %lld %lld", conf,
                           ln, w[0], (long long)x, (long long)y);
            else
                rc = list_tile(p, conf, ln, i);
        }
        any = 1;
    }
    if (rc == STORE_OK && ferror(f))
        rc = PFAIL(p, STORE_EIO, "%s: read error", conf);
    fclose(f);
    if (rc == STORE_OK && !any)
        rc = PFAIL(p, STORE_EFORMAT, "%s: lists no stack", conf);
    return rc;
}

/* Second pass over index.txt (lib/tiles has already checked every line): collect the listed
 * tiles' planes into entries[]. Returns a STORE_ code; *n gets the number collected. */
static int collect_planes(struct store_plan *p, const char *index, int *n)
{
    FILE *f = fopen(index, "r");
    if (!f)
        return PFAIL(p, STORE_EIO, "%s: cannot open: %s", index, strerror(errno));
    char line[LINE_LEN];
    int ln = 0, rc = STORE_OK, r;
    *n = 0;
    while (rc == STORE_OK && (r = read_line(f, line, sizeof line)) != 0) {
        ln++;
        if (r < 0) {
            rc = PFAIL(p, STORE_ETOOBIG, "%s:%d: line too long", index, ln);
            break;
        }
        if (line[0] == '\0' || line[0] == '#')
            continue;
        char *col[NCOLS];
        int64_t x, y, plane, w, h;
        double z;
        char *end;
        if (split_words(line, col, NCOLS) != NCOLS || parse_i64(col[1], &x) ||
            parse_i64(col[2], &y) || parse_i64(col[3], &plane) || parse_i64(col[6], &w) ||
            parse_i64(col[7], &h)) {
            rc = PFAIL(p, STORE_EFORMAT, "%s:%d: not an index line", index, ln);
            break;
        }
        z = strtod(col[5], &end);
        if (*end != '\0' || !isfinite(z)) {
            rc = PFAIL(p, STORE_EFORMAT, "%s:%d: z_um is not a number", index, ln);
            break;
        }
        int t = tiles_find(&tiles, col[0], x, y);
        if (t < 0 || !listed_line[t])
            continue;
        if (*n == CS_STORE_FRAMES_MAX) {
            rc = PFAIL(p, STORE_ETOOBIG, "%s:%d: the listed stacks have more than %d planes",
                       index, ln, CS_STORE_FRAMES_MAX);
            break;
        }
        if (w <= 0 || h <= 0 || w > 65535 || h > 65535) {
            rc = PFAIL(p, STORE_EFORMAT, "%s:%d: width and height must be 1 to 65535", index,
                       ln);
            break;
        }
        if (col[8][0] == '/' || strstr(col[8], "..") != NULL) {
            rc = PFAIL(p, STORE_EFORMAT, "%s:%d: the frame file must be a path inside the "
                       "frames folder, not '%s'", index, ln, col[8]);
            break;
        }
        if (strlen(col[8]) >= sizeof entries[0].file) {
            rc = PFAIL(p, STORE_ETOOBIG, "%s:%d: frame file name too long", index, ln);
            break;
        }
        struct entry *e = &entries[(*n)++];
        e->tile = t;
        e->plane = (int)plane;
        e->width = (int)w;
        e->height = (int)h;
        e->z_um = z;
        snprintf(e->file, sizeof e->file, "%s", col[8]);
    }
    if (rc == STORE_OK && ferror(f))
        rc = PFAIL(p, STORE_EIO, "%s: read error", index);
    fclose(f);
    return rc;
}

int store_plan_load(struct store_plan *p, const char *frames_dir, const char *stacks_conf)
{
    if (!p || !frames_dir || !stacks_conf)
        return STORE_EINVAL;
    memset(p, 0, sizeof *p);
    memset(listed_line, 0, sizeof listed_line);
    if (snprintf(p->frames_dir, sizeof p->frames_dir, "%s", frames_dir) >=
        (int)sizeof p->frames_dir)
        return PFAIL(p, STORE_ETOOBIG, "frames folder name too long");
    char index[STORE_PATH_LEN + 16];
    snprintf(index, sizeof index, "%s/index.txt", frames_dir);

    int trc = tiles_load(&tiles, index);
    if (trc != TILES_OK)
        return PFAIL(p, trc == TILES_EIO ? STORE_EIO : trc == TILES_ETOOBIG ? STORE_ETOOBIG :
                     STORE_EFORMAT, "%s", tiles.err);
    int rc = read_stacks_conf(p, stacks_conf);
    int n = 0;
    if (rc == STORE_OK)
        rc = collect_planes(p, index, &n);
    if (rc != STORE_OK)
        return rc;
    if (n == 0)   /* cannot happen: every listed tile has at least one plane in index.txt */
        return PFAIL(p, STORE_EFORMAT, "%s: the listed stacks have no planes", index);

    qsort(entries, (size_t)n, sizeof entries[0], entry_order);
    struct cs_store_header *h = &p->h;
    for (int i = 0; i < n; i++) {
        const struct entry *e = &entries[i];
        if (e->width != entries[0].width || e->height != entries[0].height)
            return PFAIL(p, STORE_EFORMAT, "%s: %s is %dx%d, but %s is %dx%d: every frame in "
                         "the store must have one size", index, e->file, e->width, e->height,
                         entries[0].file, entries[0].width, entries[0].height);
        if (i > 0 && entries[i - 1].tile == e->tile && entries[i - 1].z_um == e->z_um)
            return PFAIL(p, STORE_EFORMAT, "%s: %s and %s are planes of one tile with the "
                         "same z (%.4f um)", index, entries[i - 1].file, e->file, e->z_um);
        struct cs_store_tile *t = &h->tiles[e->tile];
        if (t->planes == 0) {
            t->first_slot = i;
            t->z_min_um = e->z_um;
        }
        t->planes++;
        t->z_max_um = e->z_um;
        h->frames[i] = (struct cs_store_frame){ e->z_um, e->tile, e->plane };
        snprintf(p->file[i], sizeof p->file[i], "%s", e->file);
    }

    uint64_t hash = STORE_FNV_START;
    if (hash_file(index, &hash) != 0)
        return PFAIL(p, STORE_EIO, "%s: cannot read", index);
    hash = store_fnv1a(hash, "\0stacks.conf\0", 13);
    if (hash_file(stacks_conf, &hash) != 0)
        return PFAIL(p, STORE_EIO, "%s: cannot read", stacks_conf);

    h->magic = CS_STORE_MAGIC;
    h->version = CS_STORE_VERSION;
    h->ready = 0;
    h->frame_count = (uint32_t)n;
    h->tile_count = (uint32_t)tiles.n;
    h->width = (uint32_t)entries[0].width;
    h->height = (uint32_t)entries[0].height;
    h->frame_bytes = (uint64_t)h->width * h->height;
    h->frames_offset = store_frames_offset();
    h->total_bytes = h->frames_offset + (uint64_t)n * h->frame_bytes;
    h->source_hash = hash;
    return STORE_OK;
}

/* ---- filling ----------------------------------------------------------------------------- */

int store_fill(struct store_plan *p, void *base, size_t len)
{
    if (!p || !base)
        return STORE_EINVAL;
    const struct cs_store_header *h = &p->h;
    if (len < h->total_bytes)
        return PFAIL(p, STORE_EINVAL, "the store is %zu bytes; it needs %llu", len,
                     (unsigned long long)h->total_bytes);
    struct cs_store_header *out = base;
    memcpy(out, h, sizeof *h);
    out->ready = 0;
    unsigned char *pix = (unsigned char *)base + h->frames_offset;
    for (uint32_t s = 0; s < h->frame_count; s++) {
        char path[STORE_PATH_LEN * 2];
        snprintf(path, sizeof path, "%s/%s", p->frames_dir, p->file[s]);
        FILE *f = fopen(path, "rb");
        if (!f)
            return PFAIL(p, STORE_EIO, "%s: cannot open: %s", path, strerror(errno));
        size_t got = fread(pix + (uint64_t)s * h->frame_bytes, 1, h->frame_bytes, f);
        int extra = (got == h->frame_bytes) ? fgetc(f) : EOF;
        int bad = ferror(f);
        fclose(f);
        if (bad)
            return PFAIL(p, STORE_EIO, "%s: read error", path);
        if (got != h->frame_bytes || extra != EOF)
            return PFAIL(p, STORE_EIO, "%s: expected exactly %llu bytes (%ux%u), found %s",
                         path, (unsigned long long)h->frame_bytes, h->width, h->height,
                         got != h->frame_bytes ? "fewer" : "more");
    }
    /* Last: the ready flag. A release store: every write above is visible to any process that
     * reads ready = 1 with an acquire load (store_check()). */
    __atomic_store_n(&out->ready, 1u, __ATOMIC_RELEASE);
    return STORE_OK;
}

/* ---- reading ----------------------------------------------------------------------------- */

int store_check(const void *base, size_t len, char *err, size_t err_len)
{
    char dummy[8];
    if (!err) {
        err = dummy;
        err_len = sizeof dummy;
    }
    if (!base)
        return fail(err, err_len, STORE_EINVAL, "no store");
    if (len < sizeof(struct cs_store_header))
        return fail(err, err_len, STORE_EBADSTORE, "the store is %zu bytes, smaller than its "
                    "header (%zu)", len, sizeof(struct cs_store_header));
    const struct cs_store_header *h = base;
    if (h->magic != CS_STORE_MAGIC)
        return fail(err, err_len, STORE_EBADSTORE, "not a frame store (magic number %#llx)",
                    (unsigned long long)h->magic);
    if (h->version != CS_STORE_VERSION)
        return fail(err, err_len, STORE_EBADSTORE, "format version %u, expected %u",
                    h->version, CS_STORE_VERSION);
    /* Acquire load: pairs with store_fill()'s release store of the flag. */
    if (__atomic_load_n(&h->ready, __ATOMIC_ACQUIRE) != 1)
        return fail(err, err_len, STORE_ENOTREADY, "the store's ready flag is not set (its "
                    "loader has not finished, or died)");
    if (h->frame_count == 0 || h->frame_count > CS_STORE_FRAMES_MAX ||
        h->tile_count == 0 || h->tile_count > CS_STORE_TILES_MAX ||
        h->width == 0 || h->height == 0 ||
        h->frame_bytes != (uint64_t)h->width * h->height ||
        h->frames_offset != store_frames_offset() ||
        h->total_bytes != h->frames_offset + (uint64_t)h->frame_count * h->frame_bytes)
        return fail(err, err_len, STORE_EBADSTORE, "the header's sizes do not agree");
    if (h->total_bytes > len)
        return fail(err, err_len, STORE_EBADSTORE, "the store is %zu bytes; its header says "
                    "%llu", len, (unsigned long long)h->total_bytes);
    uint32_t slots = 0;
    for (uint32_t t = 0; t < h->tile_count; t++) {
        const struct cs_store_tile *e = &h->tiles[t];
        if (e->planes == 0)
            continue;
        if (e->planes < 0 || e->first_slot < 0 ||
            (uint64_t)e->first_slot + (uint64_t)e->planes > h->frame_count)
            return fail(err, err_len, STORE_EBADSTORE, "tile %u's slots are out of range", t);
        for (int32_t k = 0; k < e->planes; k++) {
            const struct cs_store_frame *f = &h->frames[e->first_slot + k];
            if (f->tile != (int32_t)t || !isfinite(f->z_um) ||
                (k > 0 && !(f->z_um > h->frames[e->first_slot + k - 1].z_um)))
                return fail(err, err_len, STORE_EBADSTORE, "tile %u's frame table is not "
                            "in order of z, or names another tile", t);
        }
        if (h->frames[e->first_slot].z_um != e->z_min_um ||
            h->frames[e->first_slot + e->planes - 1].z_um != e->z_max_um)
            return fail(err, err_len, STORE_EBADSTORE, "tile %u's z range does not match its "
                        "planes", t);
        slots += (uint32_t)e->planes;
    }
    if (slots != h->frame_count)
        return fail(err, err_len, STORE_EBADSTORE, "the tiles hold %u slots, the header says "
                    "%u", slots, h->frame_count);
    if (err_len > 0)
        err[0] = '\0';
    return STORE_OK;
}

int store_nearest(const struct cs_store_header *h, int tile, double z_um, int *slot,
                  int *out_of_stack)
{
    if (!h || !slot || !out_of_stack || !isfinite(z_um))
        return STORE_EINVAL;
    if (tile < 0 || (uint32_t)tile >= h->tile_count || h->tiles[tile].planes <= 0)
        return STORE_ENOTILE;
    const struct cs_store_tile *t = &h->tiles[tile];
    /* Planes are in order of z, lowest first, so the first plane with the smallest distance
     * is the lower one of two equally near planes. */
    int best = t->first_slot;
    double best_d = fabs(h->frames[best].z_um - z_um);
    for (int s = t->first_slot + 1; s < t->first_slot + t->planes; s++) {
        double d = fabs(h->frames[s].z_um - z_um);
        if (d < best_d) {
            best = s;
            best_d = d;
        }
    }
    *slot = best;
    *out_of_stack = (z_um < t->z_min_um || z_um > t->z_max_um);
    return STORE_OK;
}

const uint8_t *store_pixels(const void *base, int slot)
{
    const struct cs_store_header *h = base;
    return (const uint8_t *)base + h->frames_offset + (uint64_t)slot * h->frame_bytes;
}

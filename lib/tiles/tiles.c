// Reads the frames' index.txt and numbers its tiles; the rules are in tiles.h
#include "tiles.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE_MAX_LEN 1024
#define NCOLS 9

// Which plane numbers each tile has had while reading, to refuse a repeat.
static unsigned char seen_plane[TILES_MAX][TILES_MAX_PLANES];

static int fail(struct tiles *t, int code, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t->err, sizeof t->err, fmt, ap);
    va_end(ap);
    return code;
}

// Takes text that must be one whole decimal number fitting int64_t; returns 0 with *out set, or -1.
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

// Takes text that must be one finite decimal number; returns 0 with *out set, or -1.
static int parse_double(const char *s, double *out)
{
    if (*s == '\0')
        return -1;
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    if (errno != 0 || *end != '\0' || !isfinite(v))
        return -1;
    *out = v;
    return 0;
}

// Returns 0 for blood tiles, 1 for zea/8, 2 for USAF/11, -1 for an unknown stack.
static int stack_rank(const char *stack)
{
    if (strcmp(stack, TILES_STACK_BLOOD) == 0) return 0;
    if (strcmp(stack, TILES_STACK_ZEA) == 0)   return 1;
    if (strcmp(stack, TILES_STACK_USAF) == 0)  return 2;
    return -1;
}

// Tile-number order: blood tiles by y, then x; then zea/8; then USAF/11.
static int tile_order(const void *pa, const void *pb)
{
    const struct tiles_tile *a = pa, *b = pb;
    int ra = stack_rank(a->stack), rb = stack_rank(b->stack);
    if (ra != rb)
        return ra < rb ? -1 : 1;
    if (a->y_steps != b->y_steps)
        return a->y_steps < b->y_steps ? -1 : 1;
    if (a->x_steps != b->x_steps)
        return a->x_steps < b->x_steps ? -1 : 1;
    return 0;
}

int tiles_find(const struct tiles *t, const char *stack, int64_t x_steps, int64_t y_steps)
{
    for (int i = 0; i < t->n; i++)
        if (strcmp(t->t[i].stack, stack) == 0 && t->t[i].x_steps == x_steps &&
            t->t[i].y_steps == y_steps)
            return i;
    return -1;
}

int tiles_load(struct tiles *t, const char *path)
{
    memset(t, 0, sizeof *t);
    memset(seen_plane, 0, sizeof seen_plane);
    FILE *f = fopen(path, "r");
    if (!f)
        return fail(t, TILES_EIO, "%s: cannot open: %s", path, strerror(errno));

    char line[LINE_MAX_LEN];
    int lineno = 0, rc = TILES_OK;
    while (fgets(line, sizeof line, f)) {
        lineno++;
        size_t len = strlen(line);
        if (len > 0 && line[len - 1] == '\n')
            line[--len] = '\0';
        else if (!feof(f)) {
            rc = fail(t, TILES_ETOOBIG, "%s:%d: line longer than %d characters", path, lineno,
                      LINE_MAX_LEN - 2);
            break;
        }
        if (len > 0 && line[len - 1] == '\r')
            line[--len] = '\0';
        if (len == 0 || line[0] == '#')
            continue;

        // Exactly nine columns, split on single spaces.
        char *col[NCOLS];
        int ncol = 0;
        char *p = line;
        for (;;) {
            if (ncol == NCOLS) {
                // Too many columns
                ncol++;
                break;
            }
            col[ncol++] = p;
            char *sp = strchr(p, ' ');
            if (!sp)
                break;
            *sp = '\0';
            p = sp + 1;
        }
        int64_t x, y, plane, zst, w, h;
        double z;
        if (ncol != NCOLS || parse_i64(col[1], &x) || parse_i64(col[2], &y) ||
            parse_i64(col[3], &plane) || parse_i64(col[4], &zst) || parse_double(col[5], &z) ||
            parse_i64(col[6], &w) || parse_i64(col[7], &h) || col[8][0] == '\0') {
            rc = fail(t, TILES_EFORMAT, "%s:%d: not \"stack tile_x tile_y plane z_steps z_um "
                      "width height file\"", path, lineno);
            break;
        }
        if (stack_rank(col[0]) < 0) {
            rc = fail(t, TILES_EFORMAT, "%s:%d: unknown stack '%s' (expected %s, %s or %s)",
                      path, lineno, col[0], TILES_STACK_BLOOD, TILES_STACK_ZEA,
                      TILES_STACK_USAF);
            break;
        }
        if (plane < 0 || plane >= TILES_MAX_PLANES) {
            rc = fail(t, TILES_ETOOBIG, "%s:%d: plane number %lld is outside 0..%d", path,
                      lineno, (long long)plane, TILES_MAX_PLANES - 1);
            break;
        }

        int i = tiles_find(t, col[0], x, y);
        if (i < 0) {
            if (stack_rank(col[0]) > 0) {
                for (int k = 0; k < t->n; k++)
                    if (strcmp(t->t[k].stack, col[0]) == 0) {
                        rc = fail(t, TILES_EFORMAT, "%s:%d: %s has more than one (tile_x, "
                                  "tile_y)", path, lineno, col[0]);
                        goto done;
                    }
            }
            if (t->n == TILES_MAX) {
                rc = fail(t, TILES_ETOOBIG, "%s:%d: more than %d tiles", path, lineno,
                          TILES_MAX);
                break;
            }
            i = t->n++;
            snprintf(t->t[i].stack, sizeof t->t[i].stack, "%s", col[0]);
            t->t[i].x_steps = x;
            t->t[i].y_steps = y;
            t->t[i].z_min_um = z;
            t->t[i].z_max_um = z;
        }
        if (seen_plane[i][plane]) {
            rc = fail(t, TILES_EFORMAT, "%s:%d: %s %lld_%lld has plane %lld twice", path, lineno,
                      col[0], (long long)x, (long long)y, (long long)plane);
            break;
        }
        seen_plane[i][plane] = 1;
        t->t[i].planes++;
        if (z < t->t[i].z_min_um) t->t[i].z_min_um = z;
        if (z > t->t[i].z_max_um) t->t[i].z_max_um = z;
    }
done:
    if (rc == TILES_OK && ferror(f))
        rc = fail(t, TILES_EIO, "%s: read error", path);
    fclose(f);
    if (rc != TILES_OK) {
        t->n = 0;
        return rc;
    }
    if (t->n == 0)
        return fail(t, TILES_EFORMAT, "%s: no tiles", path);
    qsort(t->t, (size_t)t->n, sizeof t->t[0], tile_order);
    return TILES_OK;
}

/*
 * scan.c: scand's scan order, decisions and progress file. See scan.h for the rules.
 * POSIX file calls only (open, write, fsync, rename); no QNX calls.
 */
#define _POSIX_C_SOURCE 200809L

#include "scan.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "clearsweep.h"

static void set_err(char *err, size_t len, const char *fmt, ...)
{
    if (!err || len == 0)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, len, fmt, ap);
    va_end(ap);
}

/* ---- the order ----------------------------------------------------------------------------- */

int scan_snake_order(const struct tiles *t, const char *stack, int *out, int max)
{
    if (!t || !stack || !out || max < 0)
        return SCAN_EINVAL;
    /* lib/tiles numbers a stack's tiles by tile_y, then tile_x, so each row (one y) is a run of
     * consecutive tile numbers in increasing x. Collect the stack's tiles in that order. */
    int list[TILES_MAX], n = 0;
    for (int i = 0; i < t->n; i++)
        if (strcmp(t->t[i].stack, stack) == 0)
            list[n++] = i;
    if (n == 0 || n > max)
        return SCAN_EINVAL;
    int k = 0, row = 0;
    for (int a = 0; a < n; ) {
        int b = a;
        while (b < n && t->t[list[b]].y_steps == t->t[list[a]].y_steps)
            b++;
        /* Tiles list[a .. b-1] form one row. Even rows (from 0) go in increasing x, odd rows
         * back in decreasing x. */
        for (int j = 0; j < b - a; j++)
            out[k++] = (row % 2 == 0) ? list[a + j] : list[b - 1 - j];
        row++;
        a = b;
    }
    return k;
}

/* ---- what to do after a reply ------------------------------------------------------------- */

enum scan_action scan_decide(int af_status, int is_blood, int edge_retried)
{
    switch (af_status) {
    case CS_AF_OK:
        return SCAN_DONE;
    case CS_AF_LOW_SIGNAL:
        return SCAN_FLAGGED;
    case CS_AF_EDGE:
        /* On a blood tile the sweep already covers the whole stack, so EDGE means the focus
         * is not in the data at all: flag at once (plan, "EDGE means something different on a
         * blood tile"). On zea or USAF: widen and retry once, then flag (Flow A step 10). */
        if (is_blood || edge_retried)
            return SCAN_FLAGGED;
        return SCAN_EDGE_RETRY;
    case CS_AF_CAMERA_FAULT:
        return SCAN_FAULT_REPEAT;
    default:
        return SCAN_STOP;
    }
}

const char *scan_tile_result_name(enum scan_action a)
{
    switch (a) {
    case SCAN_DONE:         return "done";
    case SCAN_FLAGGED:      return "flagged";
    case SCAN_EDGE_RETRY:   return "retry";
    case SCAN_FAULT_REPEAT: return "retry";
    default:                return NULL;
    }
}

/* ---- drift tracking ----------------------------------------------------------------------- */

enum scan_offset_why scan_next_offset(struct scan_track *s, int last_status, double last_peak_um,
                                      double last_mid_um, double half_range_um)
{
    if (!s)
        return SCAN_OFFSET_ZERO;
    s->dropped_um = 0;
    if (last_status == SCAN_PREV_SAME_TILE)
        return SCAN_OFFSET_KEPT;          /* offset and baseline as they were */
    if (last_status == CS_AF_OK && isfinite(last_peak_um) && isfinite(last_mid_um)) {
        double e = last_peak_um - last_mid_um;
        if (!s->have_base) {
            /* First OK tile since a reset: it is the baseline; nothing has moved yet. */
            s->have_base = 1;
            s->base_um = e;
            s->offset_um = 0;
            return SCAN_OFFSET_BASELINE;
        }
        double v = e - s->base_um;
        if (!(fabs(v) <= half_range_um)) {   /* also catches a NaN half-range */
            s->have_base = 0;
            s->offset_um = 0;
            s->dropped_um = v;
            return SCAN_OFFSET_RESET_SIZE;
        }
        s->offset_um = v;
        return SCAN_OFFSET_CARRIED;
    }
    /* Anything else (SCAN_PREV_NONE, SCAN_PREV_CALL_FAILED, EDGE, LOW_SIGNAL, CAMERA_FAULT,
     * BUSY, ERROR, an unknown status): a reset. */
    s->have_base = 0;
    s->offset_um = 0;
    return SCAN_OFFSET_ZERO;
}

/* ---- the progress file ---------------------------------------------------------------------- */

#define PROGRESS_COMMENT "# scand progress: written by scand (temporary file, fsync, rename)"

static int is_word(const char *s, size_t max)
{
    size_t n = strnlen(s, max);
    if (n == 0 || n == max)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')
            return 0;
    return 1;
}

static int counts_ok(int tiles, int next_pos)
{
    return tiles >= 1 && tiles <= TILES_MAX && next_pos >= 1 && next_pos <= tiles + 1;
}

int scan_progress_format(const struct scan_progress *p, char *buf, size_t len)
{
    if (!p || !buf || !is_word(p->config_file, sizeof p->config_file) ||
        !is_word(p->stack, sizeof p->stack) || !is_word(p->method, sizeof p->method) ||
        !counts_ok(p->tiles, p->next_pos))
        return SCAN_EINVAL;
    int n = snprintf(buf, len,
                     PROGRESS_COMMENT "\n"
                     "config_file %s\n"
                     "config_hash %016" PRIx64 "\n"
                     "seed %" PRIu64 "\n"
                     "stack %s\n"
                     "method %s\n"
                     "tiles %d\n"
                     "next_pos %d\n",
                     p->config_file, p->config_hash, p->seed, p->stack, p->method, p->tiles,
                     p->next_pos);
    if (n < 0 || (size_t)n >= len)
        return SCAN_EINVAL;
    return SCAN_OK;
}

/* Whole number, digits only (no sign), into *out; 0 if not. */
static int parse_u64(const char *s, int base, uint64_t *out)
{
    if (!*s)
        return 0;
    for (const char *c = s; *c; c++) {
        int ok = base == 16 ? ((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f'))
                            : (*c >= '0' && *c <= '9');
        if (!ok)
            return 0;
    }
    errno = 0;
    char *end;
    unsigned long long v = strtoull(s, &end, base);
    if (errno || *end)
        return 0;
    *out = (uint64_t)v;
    return 1;
}

int scan_progress_parse(struct scan_progress *p, const char *text, char *err, size_t err_len)
{
    static const char *const keys[] = { "config_file", "config_hash", "seed", "stack",
                                        "method", "tiles", "next_pos" };
    const int nkeys = (int)(sizeof keys / sizeof keys[0]);
    if (!p || !text) {
        set_err(err, err_len, "progress file: bad argument");
        return SCAN_EINVAL;
    }
    memset(p, 0, sizeof *p);
    int line_no = 0, want = 0;
    const char *line = text;
    while (*line) {
        line_no++;
        const char *nl = strchr(line, '\n');
        size_t n = nl ? (size_t)(nl - line) : strlen(line);
        char buf[256];
        if (n >= sizeof buf) {
            set_err(err, err_len, "progress file line %d: too long", line_no);
            return SCAN_EFORMAT;
        }
        memcpy(buf, line, n);
        buf[n] = '\0';
        line = nl ? nl + 1 : line + n;
        if (line_no == 1) {
            if (strcmp(buf, PROGRESS_COMMENT) != 0) {
                set_err(err, err_len, "progress file line 1: not a scand progress file");
                return SCAN_EFORMAT;
            }
            continue;
        }
        char *sp = strchr(buf, ' ');
        if (!sp) {
            set_err(err, err_len, "progress file line %d: not \"key value\"", line_no);
            return SCAN_EFORMAT;
        }
        *sp = '\0';
        const char *key = buf, *val = sp + 1;
        if (want >= nkeys || strcmp(key, keys[want]) != 0) {
            set_err(err, err_len, "progress file line %d: key \"%s\" where %s was expected",
                    line_no, key, want < nkeys ? keys[want] : "the end of the file");
            return SCAN_EFORMAT;
        }
        uint64_t u = 0;
        int ok = 1;
        switch (want) {
        case 0:
            ok = strlen(val) < sizeof p->config_file && is_word(val, sizeof p->config_file);
            if (ok) strcpy(p->config_file, val);
            break;
        case 1: ok = strlen(val) == 16 && parse_u64(val, 16, &p->config_hash); break;
        case 2: ok = parse_u64(val, 10, &p->seed); break;
        case 3:
            ok = strlen(val) < sizeof p->stack && is_word(val, sizeof p->stack);
            if (ok) strcpy(p->stack, val);
            break;
        case 4:
            ok = strlen(val) < sizeof p->method && is_word(val, sizeof p->method);
            if (ok) strcpy(p->method, val);
            break;
        case 5: ok = parse_u64(val, 10, &u) && u <= TILES_MAX; p->tiles = (int)u; break;
        case 6: ok = parse_u64(val, 10, &u) && u <= TILES_MAX + 1; p->next_pos = (int)u; break;
        }
        if (!ok) {
            set_err(err, err_len, "progress file line %d: bad value for %s: \"%s\"", line_no,
                    key, val);
            return SCAN_EFORMAT;
        }
        want++;
    }
    if (line_no == 0) {
        set_err(err, err_len, "progress file: empty");
        return SCAN_EFORMAT;
    }
    if (want < nkeys) {
        set_err(err, err_len, "progress file: %s is missing", keys[want]);
        return SCAN_EFORMAT;
    }
    if (!counts_ok(p->tiles, p->next_pos)) {
        set_err(err, err_len, "progress file: tiles %d, next_pos %d out of range", p->tiles,
                p->next_pos);
        return SCAN_EFORMAT;
    }
    return SCAN_OK;
}

int scan_progress_same_scan(const struct scan_progress *a, const struct scan_progress *b)
{
    return strcmp(a->config_file, b->config_file) == 0 && a->config_hash == b->config_hash &&
           a->seed == b->seed && strcmp(a->stack, b->stack) == 0 &&
           strcmp(a->method, b->method) == 0 && a->tiles == b->tiles;
}

int scan_save_atomic(const char *path, const char *text, size_t len, char *err, size_t err_len)
{
    char tmp[1024], dir[1024];
    if (!path || !text || snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
        set_err(err, err_len, "bad path");
        return SCAN_EINVAL;
    }
    /* The folder that holds path, for the last fsync(). */
    const char *slash = strrchr(path, '/');
    if (slash == path)
        snprintf(dir, sizeof dir, "/");
    else if (slash)
        snprintf(dir, sizeof dir, "%.*s", (int)(slash - path), path);
    else
        snprintf(dir, sizeof dir, ".");

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd == -1) {
        set_err(err, err_len, "cannot create %s: %s", tmp, strerror(errno));
        return SCAN_EIO;
    }
    size_t done = 0;
    while (done < len) {
        ssize_t w = write(fd, text + done, len - done);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0) {
            set_err(err, err_len, "write %s: %s", tmp, w < 0 ? strerror(errno) : "no progress");
            close(fd);
            unlink(tmp);
            return SCAN_EIO;
        }
        done += (size_t)w;
    }
    /* fsync(): wait until the file's bytes are on the disk, not only in the file system's
     * cache, so the rename below can never publish a file whose bytes were lost. */
    if (fsync(fd) != 0) {
        set_err(err, err_len, "fsync %s: %s", tmp, strerror(errno));
        close(fd);
        unlink(tmp);
        return SCAN_EIO;
    }
    if (close(fd) != 0) {
        set_err(err, err_len, "close %s: %s", tmp, strerror(errno));
        unlink(tmp);
        return SCAN_EIO;
    }
    /* rename(): replaces path in one step; a reader sees the old file or the new one. */
    if (rename(tmp, path) != 0) {
        set_err(err, err_len, "rename %s to %s: %s", tmp, path, strerror(errno));
        unlink(tmp);
        return SCAN_EIO;
    }
    /* fsync() on the folder: make the rename itself reach the disk. */
    int dfd = open(dir, O_RDONLY);
    if (dfd == -1) {
        set_err(err, err_len, "open folder %s: %s", dir, strerror(errno));
        return SCAN_EIO;
    }
    int rc = fsync(dfd);
    int e = errno;
    close(dfd);
    if (rc != 0) {
        set_err(err, err_len, "fsync folder %s: %s", dir, strerror(e));
        return SCAN_EIO;
    }
    return SCAN_OK;
}

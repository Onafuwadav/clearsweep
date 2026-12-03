/*
 * stamp.c: see stamp.h. Plain C, no QNX calls.
 */
#include "stamp.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

const char *const stamp_formats[] = {
    STAMP_FOCUSD_FRAME, STAMP_FOCUSD_SWEEP, STAMP_SCAND_TILE, STAMP_FAULT_LOG,
    STAMP_CAMD_FRAME, STAMP_STAGED_MOVE, STAMP_INSPECTD_BURST, STAMP_BENCH_REQUEST,
    NULL
};

static const char *const stamp_cols[] = {
    STAMP_COLS_FOCUSD_FRAME, STAMP_COLS_FOCUSD_SWEEP, STAMP_COLS_SCAND_TILE,
    STAMP_COLS_FAULT_LOG, STAMP_COLS_CAMD_FRAME, STAMP_COLS_STAGED_MOVE,
    STAMP_COLS_INSPECTD_BURST, STAMP_COLS_BENCH_REQUEST,
    NULL
};

const char *stamp_columns(const char *format)
{
    if (format == NULL)
        return NULL;
    for (int i = 0; stamp_formats[i] != NULL; i++) {
        if (strcmp(stamp_formats[i], format) == 0)
            return stamp_cols[i];
    }
    return NULL;
}

/* Write a message into buf (size len), formatted like printf. Returns code. */
static int fail_buf(char *buf, size_t len, int code, const char *fmt, ...)
{
    if (buf != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(buf, len, fmt, ap);
        va_end(ap);
    }
    return code;
}

static int is_space(char ch) { return ch == ' ' || ch == '\t'; }

/* 1 if s is a whole decimal number above 0 with at most 9 digits, no sign. */
static int is_positive_int(const char *s)
{
    size_t n = strlen(s);
    if (n == 0 || n > 9)
        return 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9')
            return 0;
    }
    return strspn(s, "0") < n;   /* not all zeros */
}

/* 1 if s is exactly 40 lower-case hex characters. */
static int is_commit(const char *s)
{
    if (strlen(s) != 40)
        return 0;
    return strspn(s, "0123456789abcdef") == 40;
}

/* The run-info keys, with where each value goes and how big it may be. */
struct ri_field {
    const char *key;
    size_t      offset;
    size_t      size;
};

#define RI_FIELD(name) { #name, offsetof(struct stamp_run_info, name), \
                         sizeof(((struct stamp_run_info *)0)->name) }

static const struct ri_field ri_fields[] = {
    RI_FIELD(git_commit), RI_FIELD(qemu_version), RI_FIELD(qemu_args), RI_FIELD(host_cpu),
    RI_FIELD(kvm), RI_FIELD(vcpus), RI_FIELD(guest_ram_mb),
};
#define RI_NFIELDS ((int)(sizeof ri_fields / sizeof ri_fields[0]))

int stamp_parse_run_info(struct stamp_run_info *ri, const char *text)
{
    if (ri == NULL)
        return STAMP_EINVAL;
    memset(ri, 0, sizeof *ri);
    if (text == NULL)
        return fail_buf(ri->err, sizeof ri->err, STAMP_EINVAL, "run-info: NULL text");

    int seen[RI_NFIELDS] = { 0 };
    int lineno = 0;
    const char *p = text;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = (nl != NULL) ? (size_t)(nl - p) : strlen(p);
        lineno++;
        const char *line = p;
        p += len + (nl != NULL ? 1 : 0);

        if (memchr(line, '\r', len) != NULL)
            return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO,
                            "run-info:%d: carriage return (use Unix line endings)", lineno);
        while (len > 0 && is_space(line[0])) { line++; len--; }
        while (len > 0 && is_space(line[len - 1])) len--;
        if (len == 0 || line[0] == '#')
            continue;

        const char *eq = memchr(line, '=', len);
        if (eq == NULL)
            return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO,
                            "run-info:%d: no '='", lineno);
        size_t klen = (size_t)(eq - line);
        while (klen > 0 && is_space(line[klen - 1])) klen--;
        const char *v = eq + 1;
        size_t vlen = len - (size_t)(v - line);
        while (vlen > 0 && is_space(v[0])) { v++; vlen--; }

        int f = -1;
        for (int i = 0; i < RI_NFIELDS; i++) {
            if (strlen(ri_fields[i].key) == klen && strncmp(ri_fields[i].key, line, klen) == 0)
                f = i;
        }
        if (f < 0)
            return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO,
                            "run-info:%d: unknown key '%.*s'", lineno, (int)klen, line);
        if (seen[f])
            return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO,
                            "run-info:%d: key '%s' given twice", lineno, ri_fields[f].key);
        if (vlen == 0)
            return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO,
                            "run-info:%d: empty value for '%s'", lineno, ri_fields[f].key);
        if (vlen + 1 > ri_fields[f].size)
            return fail_buf(ri->err, sizeof ri->err, STAMP_ETOOBIG,
                            "run-info:%d: value of '%s' longer than %zu characters", lineno,
                            ri_fields[f].key, ri_fields[f].size - 1);
        char *dst = (char *)ri + ri_fields[f].offset;
        memcpy(dst, v, vlen);
        dst[vlen] = '\0';
        seen[f] = 1;
    }

    for (int i = 0; i < RI_NFIELDS; i++) {
        if (!seen[i])
            return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO,
                            "run-info: required key '%s' is missing", ri_fields[i].key);
    }
    if (!is_commit(ri->git_commit))
        return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO,
                        "run-info: git_commit '%s' is not 40 lower-case hex characters",
                        ri->git_commit);
    if (strcmp(ri->kvm, "on") != 0 && strcmp(ri->kvm, "off") != 0)
        return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO,
                        "run-info: kvm '%s' is not on or off", ri->kvm);
    if (!is_positive_int(ri->vcpus))
        return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO,
                        "run-info: vcpus '%s' is not a whole number above 0", ri->vcpus);
    if (!is_positive_int(ri->guest_ram_mb))
        return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO,
                        "run-info: guest_ram_mb '%s' is not a whole number above 0",
                        ri->guest_ram_mb);
    return STAMP_OK;
}

int stamp_read_run_info(struct stamp_run_info *ri, const char *path)
{
    if (ri == NULL)
        return STAMP_EINVAL;
    memset(ri, 0, sizeof *ri);
    if (path == NULL)
        return fail_buf(ri->err, sizeof ri->err, STAMP_EINVAL, "run-info: NULL path");

    /* Static, not on the stack, because it is 8 KB. Call from one thread at a time. */
    static char buf[STAMP_MAX_RUNINFO_TEXT + 1];
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return fail_buf(ri->err, sizeof ri->err, STAMP_EIO, "%s: cannot open", path);
    size_t got = fread(buf, 1, STAMP_MAX_RUNINFO_TEXT, f);
    int read_err = ferror(f);
    int more = (fgetc(f) != EOF);
    fclose(f);
    if (read_err)
        return fail_buf(ri->err, sizeof ri->err, STAMP_EIO, "%s: read error", path);
    if (more)
        return fail_buf(ri->err, sizeof ri->err, STAMP_ETOOBIG,
                        "%s: larger than %d bytes", path, STAMP_MAX_RUNINFO_TEXT);
    buf[got] = '\0';
    if (strlen(buf) != got)
        return fail_buf(ri->err, sizeof ri->err, STAMP_ERUNINFO, "%s: contains a NUL byte",
                        path);
    return stamp_parse_run_info(ri, buf);
}

int stamp_write(FILE *out, const char *format, const char *writer, struct config *cfg,
                const struct stamp_run_info *ri, char *err, size_t err_len)
{
    /* Check everything first, so a failure writes nothing. */
    if (out == NULL || cfg == NULL || ri == NULL)
        return fail_buf(err, err_len, STAMP_EINVAL, "stamp_write: NULL argument");
    const char *cols = stamp_columns(format);
    if (cols == NULL)
        return fail_buf(err, err_len, STAMP_EINVAL, "stamp_write: unknown format '%s'",
                        format != NULL ? format : "(null)");
    if (writer == NULL || writer[0] == '\0' || strpbrk(writer, "\r\n") != NULL)
        return fail_buf(err, err_len, STAMP_EINVAL, "stamp_write: empty or multi-line writer");
    if (!is_commit(ri->git_commit))
        return fail_buf(err, err_len, STAMP_EINVAL,
                        "stamp_write: run info not loaded (no valid git_commit)");
    uint64_t seed;
    if (config_seed(cfg, &seed) != CONFIG_OK)
        return fail_buf(err, err_len, STAMP_ESEED, "stamp_write: %s", config_error(cfg));

    fprintf(out, "# stamp: %d\n", STAMP_VERSION);
    fprintf(out, "# format: %s\n", format);
    fprintf(out, "# writer: %s\n", writer);
    fprintf(out, "# git_commit: %s\n", ri->git_commit);
    fprintf(out, "# config_file: %s\n", cfg->name);
    fprintf(out, "# seed: %" PRIu64 "\n", seed);
    fprintf(out, "# qemu_version: %s\n", ri->qemu_version);
    fprintf(out, "# qemu_args: %s\n", ri->qemu_args);
    fprintf(out, "# host_cpu: %s\n", ri->host_cpu);
    fprintf(out, "# kvm: %s\n", ri->kvm);
    fprintf(out, "# vcpus: %s\n", ri->vcpus);
    fprintf(out, "# guest_ram_mb: %s\n", ri->guest_ram_mb);
    fprintf(out, "# config_lines: %d\n", cfg->line_count);

    /* One "# config:" line per line of the file, blank lines included ("# config:" alone). */
    const char *p = cfg->text;
    const char *end = cfg->text + cfg->text_len;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t len = (nl != NULL) ? (size_t)(nl - p) : (size_t)(end - p);
        if (len == 0)
            fputs("# config:\n", out);
        else
            fprintf(out, "# config: %.*s\n", (int)len, p);
        p += len + (nl != NULL ? 1 : 0);
    }

    fprintf(out, "%s\n", cols);
    if (ferror(out) || fflush(out) != 0)
        return fail_buf(err, err_len, STAMP_EIO, "stamp_write: write failed");
    return STAMP_OK;
}

int stamp_close(FILE *out, const char *format, int64_t pings, char *err, size_t err_len)
{
    if (out == NULL)
        return fail_buf(err, err_len, STAMP_EINVAL, "stamp_close: NULL file");
    if (stamp_columns(format) == NULL)
        return fail_buf(err, err_len, STAMP_EINVAL, "stamp_close: unknown format '%s'",
                        format != NULL ? format : "(null)");
    if (pings == STAMP_PINGS_NONE) {
        if (strcmp(format, STAMP_BENCH_REQUEST) != 0)
            return fail_buf(err, err_len, STAMP_EINVAL,
                            "stamp_close: pings 'none' is only for %s, not %s",
                            STAMP_BENCH_REQUEST, format);
        fputs("# pings: none\n", out);
    } else if (pings < 0) {
        return fail_buf(err, err_len, STAMP_EINVAL, "stamp_close: negative ping count %" PRId64,
                        pings);
    } else {
        fprintf(out, "# pings: %" PRId64 "\n", pings);
    }
    if (ferror(out) || fflush(out) != 0)
        return fail_buf(err, err_len, STAMP_EIO, "stamp_close: write failed");
    return STAMP_OK;
}

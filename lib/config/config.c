/*
 * config.c: see config.h. Plain C, no QNX calls.
 */
#include "config.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const config_processes[] = {
    "run", "staged", "camd", "focusd", "scand", "superd", "inspectd", "httpd", "csctl", "bench",
    NULL
};

/* Leave a message in c->err, formatted like printf. Returns code, so callers can
 * "return fail(c, CODE, ...)". */
static int fail(struct config *c, int code, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(c->err, sizeof c->err, fmt, ap);
    va_end(ap);
    return code;
}

static int is_lower(char ch) { return ch >= 'a' && ch <= 'z'; }
static int is_digit(char ch) { return ch >= '0' && ch <= '9'; }
static int is_space(char ch) { return ch == ' ' || ch == '\t'; }

/* 1 if the first len characters of s are a known process name. */
static int known_process(const char *s, size_t len)
{
    for (int i = 0; config_processes[i] != NULL; i++) {
        if (strlen(config_processes[i]) == len && strncmp(config_processes[i], s, len) == 0)
            return 1;
    }
    return 0;
}

/*
 * Check that key is "process.key": letters, digits and '_', each part starting with a letter,
 * exactly one '.'. Returns 0 if well formed, -1 if not, -2 if well formed but the process is
 * not known.
 */
static int check_part(const char *s, size_t len)
{
    if (len == 0 || !is_lower(s[0]))
        return -1;
    for (size_t i = 0; i < len; i++) {
        if (!is_lower(s[i]) && !is_digit(s[i]) && s[i] != '_')
            return -1;
    }
    return 0;
}

static int check_key(const char *key)
{
    const char *dot = strchr(key, '.');
    if (dot == NULL || strchr(dot + 1, '.') != NULL)
        return -1;
    if (check_part(key, (size_t)(dot - key)) != 0 || check_part(dot + 1, strlen(dot + 1)) != 0)
        return -1;
    if (!known_process(key, (size_t)(dot - key)))
        return -2;
    return 0;
}

/* Copy s[0..len) into out (size out_len) with spaces and tabs removed at both ends.
 * Returns the new length, or -1 if it does not fit. */
static long trim_copy(const char *s, size_t len, char *out, size_t out_len)
{
    while (len > 0 && is_space(s[0])) { s++; len--; }
    while (len > 0 && is_space(s[len - 1])) len--;
    if (len + 1 > out_len)
        return -1;
    memcpy(out, s, len);
    out[len] = '\0';
    return (long)len;
}

static struct config_entry *find(struct config *c, const char *key)
{
    for (int i = 0; i < c->n; i++) {
        if (strcmp(c->e[i].key, key) == 0)
            return &c->e[i];
    }
    return NULL;
}

/* Parse one line (without its '\n'). Adds an entry, or nothing for a blank or comment line. */
static int parse_line(struct config *c, const char *line, size_t len, int lineno)
{
    const char *hash = memchr(line, '#', len);
    if (hash != NULL)
        len = (size_t)(hash - line);            /* drop the comment */

    char buf[CONFIG_MAX_KEY + CONFIG_MAX_VALUE + 8];
    long blen = trim_copy(line, len, buf, sizeof buf);
    if (blen < 0)
        return fail(c, CONFIG_ETOOBIG, "%s:%d: line too long", c->name, lineno);
    if (blen == 0)
        return CONFIG_OK;                        /* blank or comment only */

    char *eq = strchr(buf, '=');
    if (eq == NULL)
        return fail(c, CONFIG_ESYNTAX, "%s:%d: no '=' in '%s'", c->name, lineno, buf);

    if (c->n >= CONFIG_MAX_ENTRIES)
        return fail(c, CONFIG_ETOOBIG, "%s:%d: more than %d settings", c->name, lineno,
                    CONFIG_MAX_ENTRIES);
    struct config_entry *en = &c->e[c->n];

    if (trim_copy(buf, (size_t)(eq - buf), en->key, sizeof en->key) < 0)
        return fail(c, CONFIG_ETOOBIG, "%s:%d: key too long", c->name, lineno);
    long vlen = trim_copy(eq + 1, strlen(eq + 1), en->value, sizeof en->value);
    if (vlen < 0)
        return fail(c, CONFIG_ETOOBIG, "%s:%d: value of '%s' too long", c->name, lineno,
                    en->key);

    int k = check_key(en->key);
    if (k == -1)
        return fail(c, CONFIG_ESYNTAX, "%s:%d: '%s' is not of the form process.key",
                    c->name, lineno, en->key);
    if (k == -2)
        return fail(c, CONFIG_EUNKNOWN, "%s:%d: unknown process in key '%s'", c->name, lineno,
                    en->key);
    if (vlen == 0)
        return fail(c, CONFIG_ESYNTAX, "%s:%d: empty value for key '%s'", c->name, lineno,
                    en->key);

    struct config_entry *old = find(c, en->key);
    if (old != NULL)
        return fail(c, CONFIG_EDUP, "%s:%d: key '%s' already set on line %d", c->name, lineno,
                    en->key, old->line);

    en->line = lineno;
    en->used = 0;
    c->n++;
    return CONFIG_OK;
}

int config_parse(struct config *c, const char *name, const char *text)
{
    if (c == NULL)
        return CONFIG_EINVAL;
    memset(c, 0, sizeof *c);
    if (name == NULL || text == NULL)
        return fail(c, CONFIG_EINVAL, "config_parse: NULL name or text");
    if (strlen(name) + 1 > sizeof c->name)
        return fail(c, CONFIG_ETOOBIG, "config file name too long");
    strcpy(c->name, name);

    size_t len = strlen(text);
    if (len + 1 > sizeof c->text)
        return fail(c, CONFIG_ETOOBIG, "%s: file larger than %d bytes", c->name,
                    CONFIG_MAX_TEXT - 1);
    memcpy(c->text, text, len + 1);
    c->text_len = len;

    const char *p = c->text;
    const char *end = c->text + len;
    int lineno = 0;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t llen = (nl != NULL) ? (size_t)(nl - p) : (size_t)(end - p);
        lineno++;
        if (memchr(p, '\r', llen) != NULL)
            return fail(c, CONFIG_ESYNTAX, "%s:%d: carriage return (use Unix line endings)",
                        c->name, lineno);
        int rc = parse_line(c, p, llen, lineno);
        if (rc != CONFIG_OK)
            return rc;
        p += llen + (nl != NULL ? 1 : 0);
    }
    c->line_count = lineno;
    return CONFIG_OK;
}

int config_load(struct config *c, const char *path)
{
    if (c == NULL)
        return CONFIG_EINVAL;
    memset(c, 0, sizeof *c);
    if (path == NULL)
        return fail(c, CONFIG_EINVAL, "config_load: NULL path");

    const char *slash = strrchr(path, '/');
    const char *name = (slash != NULL) ? slash + 1 : path;

    /* The text is read into a static buffer, not the stack, because it can be 16 KB. */
    static char buf[CONFIG_MAX_TEXT + 1];
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return fail(c, CONFIG_EIO, "%s: cannot open: %s", path, strerror(errno));
    size_t got = fread(buf, 1, sizeof buf - 1, f);
    int read_err = ferror(f);
    int more = (fgetc(f) != EOF);
    fclose(f);
    if (read_err)
        return fail(c, CONFIG_EIO, "%s: read error", path);
    if (more || got > CONFIG_MAX_TEXT - 1)
        return fail(c, CONFIG_ETOOBIG, "%s: file larger than %d bytes", path,
                    CONFIG_MAX_TEXT - 1);
    buf[got] = '\0';
    if (strlen(buf) != got)
        return fail(c, CONFIG_ESYNTAX, "%s: file contains a NUL byte", path);
    return config_parse(c, name, buf);
}

/* Shared start of every getter: check the key and find (and mark) its entry. */
static int lookup(struct config *c, const char *key, struct config_entry **en)
{
    if (c == NULL)
        return CONFIG_EINVAL;
    if (key == NULL || strlen(key) + 1 > CONFIG_MAX_KEY || check_key(key) != 0)
        return fail(c, CONFIG_EINVAL, "%s: program asked for a badly formed key '%s'",
                    c->name, key != NULL ? key : "(null)");
    *en = find(c, key);
    if (*en != NULL)
        (*en)->used = 1;
    return CONFIG_OK;
}

/* A whole number: an optional '-', then decimal digits only. strtoll would also take a
 * leading '+' or spaces; both are refused here, so "+5" is a value error. */
static int parse_int(const char *s, int64_t *out)
{
    const char *digits = (s[0] == '-') ? s + 1 : s;
    if (digits[0] < '0' || digits[0] > '9')
        return -1;
    char *end;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if (end == s || *end != '\0' || errno == ERANGE)
        return -1;
    *out = (int64_t)v;
    return 0;
}

int config_get_int(struct config *c, const char *key, int64_t def, int64_t *out)
{
    struct config_entry *en;
    int rc = lookup(c, key, &en);
    if (rc != CONFIG_OK)
        return rc;
    if (out == NULL)
        return fail(c, CONFIG_EINVAL, "config_get_int: NULL out");
    if (en == NULL) {
        *out = def;
        return CONFIG_OK;
    }
    if (parse_int(en->value, out) != 0)
        return fail(c, CONFIG_EVALUE, "%s:%d: key '%s': '%s' is not a whole number in range",
                    c->name, en->line, key, en->value);
    return CONFIG_OK;
}

int config_get_double(struct config *c, const char *key, double def, double *out)
{
    struct config_entry *en;
    int rc = lookup(c, key, &en);
    if (rc != CONFIG_OK)
        return rc;
    if (out == NULL)
        return fail(c, CONFIG_EINVAL, "config_get_double: NULL out");
    if (en == NULL) {
        *out = def;
        return CONFIG_OK;
    }
    char *end;
    errno = 0;
    double v = strtod(en->value, &end);
    /* strtod also takes hex ("0x1p3"); refuse it, so only plain decimals pass. */
    if (end == en->value || *end != '\0' || errno == ERANGE || !isfinite(v) ||
        strpbrk(en->value, "xX") != NULL)
        return fail(c, CONFIG_EVALUE, "%s:%d: key '%s': '%s' is not a finite decimal number",
                    c->name, en->line, key, en->value);
    *out = v;
    return CONFIG_OK;
}

int config_get_bool(struct config *c, const char *key, int def, int *out)
{
    struct config_entry *en;
    int rc = lookup(c, key, &en);
    if (rc != CONFIG_OK)
        return rc;
    if (out == NULL)
        return fail(c, CONFIG_EINVAL, "config_get_bool: NULL out");
    if (en == NULL) {
        *out = def ? 1 : 0;
        return CONFIG_OK;
    }
    if (strcmp(en->value, "on") == 0)
        *out = 1;
    else if (strcmp(en->value, "off") == 0)
        *out = 0;
    else
        return fail(c, CONFIG_EVALUE, "%s:%d: key '%s': '%s' is not on or off",
                    c->name, en->line, key, en->value);
    return CONFIG_OK;
}

int config_get_str(struct config *c, const char *key, const char *def, char *out,
                   size_t out_len)
{
    struct config_entry *en;
    int rc = lookup(c, key, &en);
    if (rc != CONFIG_OK)
        return rc;
    if (out == NULL || out_len == 0 || def == NULL)
        return fail(c, CONFIG_EINVAL, "config_get_str: NULL out, zero size or NULL default");
    const char *v = (en != NULL) ? en->value : def;
    if (strlen(v) + 1 > out_len)
        return fail(c, CONFIG_ETOOBIG, "%s: key '%s': value longer than %zu characters",
                    c->name, key, out_len - 1);
    strcpy(out, v);
    return CONFIG_OK;
}

/* A required whole number: CONFIG_EMISSING if absent. */
static int get_required_int(struct config *c, const char *key, int64_t *out)
{
    struct config_entry *en;
    int rc = lookup(c, key, &en);
    if (rc != CONFIG_OK)
        return rc;
    if (en == NULL)
        return fail(c, CONFIG_EMISSING, "%s: required key '%s' is missing", c->name, key);
    if (parse_int(en->value, out) != 0)
        return fail(c, CONFIG_EVALUE, "%s:%d: key '%s': '%s' is not a whole number in range",
                    c->name, en->line, key, en->value);
    return CONFIG_OK;
}

int config_seed(struct config *c, uint64_t *seed)
{
    if (c == NULL)
        return CONFIG_EINVAL;
    if (seed == NULL)
        return fail(c, CONFIG_EINVAL, "config_seed: NULL seed");
    int64_t base, repeat;
    int rc = get_required_int(c, "run.base_seed", &base);
    if (rc != CONFIG_OK)
        return rc;
    rc = get_required_int(c, "run.repeat", &repeat);
    if (rc != CONFIG_OK)
        return rc;
    if (base < 1)
        return fail(c, CONFIG_EVALUE, "%s: key 'run.base_seed' must be 1 or more", c->name);
    if (repeat < 0)
        return fail(c, CONFIG_EVALUE, "%s: key 'run.repeat' must be 0 or more", c->name);
    /* Both are at most INT64_MAX, so their sum fits in a uint64_t without wrapping. */
    *seed = (uint64_t)base + (uint64_t)repeat;
    return CONFIG_OK;
}

int config_finish(struct config *c, const char *process)
{
    if (c == NULL)
        return CONFIG_EINVAL;
    if (process == NULL || !known_process(process, strlen(process)))
        return fail(c, CONFIG_EINVAL, "config_finish: unknown process '%s'",
                    process != NULL ? process : "(null)");
    size_t plen = strlen(process);
    for (int i = 0; i < c->n; i++) {
        const struct config_entry *en = &c->e[i];
        int mine = strncmp(en->key, process, plen) == 0 && en->key[plen] == '.';
        int run = strncmp(en->key, "run.", 4) == 0;
        /* The seed keys are every process's business, whether or not it reads the seed. */
        int seed_key = strcmp(en->key, "run.base_seed") == 0 ||
                       strcmp(en->key, "run.repeat") == 0;
        if ((mine || run) && !en->used && !seed_key)
            return fail(c, CONFIG_EUNKNOWN, "%s:%d: unknown key '%s'", c->name, en->line,
                        en->key);
    }
    return CONFIG_OK;
}

const char *config_error(const struct config *c)
{
    return (c != NULL) ? c->err : "config: NULL";
}

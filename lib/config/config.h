/*
 * config.h: read one condition's config file. Plain C, no QNX calls.
 *
 * The format is fixed in docs/results-format.md ("Config files"). In short:
 *
 *     # a comment
 *     run.base_seed   = 1000
 *     camd.inheritance = off     # a comment after a value
 *
 * How a process uses it:
 *
 *     static struct config cfg;              (about 90 KB, so keep it out of the stack)
 *     if (config_load(&cfg, path) != CONFIG_OK) { print config_error(&cfg); exit; }
 *     config_seed(&cfg, &seed);              (reads run.base_seed and run.repeat; required)
 *     config_get_bool(&cfg, "camd.inheritance", 1, &inherit);   (1 = the default)
 *     ... one call per key the process knows ...
 *     if (config_finish(&cfg, "camd") != CONFIG_OK) { print config_error(&cfg); exit; }
 *
 * config_finish() is what stops a typo from passing silently: any key under "camd." or "run."
 * that no config_get_*() call asked for is an error naming that key (run.base_seed and
 * run.repeat always count as asked for). A misspelt process name
 * (for example "camdd.x") is already refused by config_load(), because the list of process
 * names is fixed below.
 *
 * Every function that can fail returns one of the CONFIG_ codes and leaves a one-line message,
 * naming the file, the line and the key, in config_error().
 *
 * No memory is allocated: struct config holds everything, with the fixed limits below.
 */
#ifndef CLEARSWEEP_CONFIG_H
#define CLEARSWEEP_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#define CONFIG_OK        0
#define CONFIG_ESYNTAX  (-1) /* a line is not "process.key = value" */
#define CONFIG_EUNKNOWN (-2) /* unknown process prefix, or a key no one asked for */
#define CONFIG_EVALUE   (-3) /* a value does not parse as the type asked for, or is out of range */
#define CONFIG_EMISSING (-4) /* a required key is absent */
#define CONFIG_EIO      (-5) /* the file could not be read */
#define CONFIG_ETOOBIG  (-6) /* the file, a line, a key or a value is past the limits below */
#define CONFIG_EINVAL   (-7) /* the caller passed a bad argument (a programming error) */
#define CONFIG_EDUP     (-8) /* the same key appears twice */

#define CONFIG_MAX_ENTRIES 256     /* settings per file */
#define CONFIG_MAX_KEY     64      /* "process.key", including the final '\0' */
#define CONFIG_MAX_VALUE   256     /* one value, including the final '\0' */
#define CONFIG_MAX_TEXT    16384   /* the whole file, including the final '\0' */
#define CONFIG_MAX_NAME    128     /* the file name without folders, including the final '\0' */
#define CONFIG_ERR_LEN     320

struct config_entry {
    char key[CONFIG_MAX_KEY];
    char value[CONFIG_MAX_VALUE];
    int  line;   /* line number in the file, from 1 */
    int  used;   /* 1 once a config_get_*() call has asked for this key */
};

struct config {
    char   name[CONFIG_MAX_NAME];  /* file name without folders, for messages and the stamp */
    char   text[CONFIG_MAX_TEXT];  /* the whole file, exactly as read, for the stamp */
    size_t text_len;
    int    line_count;             /* lines in text; a final line without '\n' counts */
    int    n;                      /* entries in use */
    struct config_entry e[CONFIG_MAX_ENTRIES];
    char   err[CONFIG_ERR_LEN];
};

/* The process names a key may start with, as a NULL-terminated list. */
extern const char *const config_processes[];

/* Read and parse the file at path. c->name is the part of path after the last '/'.
 * Uses one static read buffer, so call it from one thread at a time (processes read their
 * config once, at start). */
int config_load(struct config *c, const char *path);

/* Parse text (a whole config file) as if it had been read from a file called name. */
int config_parse(struct config *c, const char *name, const char *text);

/*
 * Typed getters. Each one marks the key as asked for. If the key is absent, *out gets the
 * default and CONFIG_OK is returned. If it is present but does not parse, *out is left alone
 * and CONFIG_EVALUE is returned. key must be "process.key" with a known process
 * (CONFIG_EINVAL otherwise).
 *   int:    a whole decimal number that fits in int64_t: an optional '-', then digits
 *           (a leading '+' is refused)
 *   double: a finite decimal number (no "inf", "nan" or hex)
 *   bool:   "on" (1) or "off" (0), nothing else
 *   str:    any value; CONFIG_ETOOBIG if it does not fit in out_len (including the '\0')
 */
int config_get_int(struct config *c, const char *key, int64_t def, int64_t *out);
int config_get_double(struct config *c, const char *key, double def, double *out);
int config_get_bool(struct config *c, const char *key, int def, int *out);
int config_get_str(struct config *c, const char *key, const char *def, char *out,
                   size_t out_len);

/*
 * The run's seed: run.base_seed + run.repeat. Both keys are required (CONFIG_EMISSING if
 * absent). run.base_seed must be 1 or more and run.repeat 0 or more, so the seed is never 0.
 */
int config_seed(struct config *c, uint64_t *seed);

/*
 * Call once a process has asked for every key it knows. Any key under "<process>." or "run."
 * that was never asked for is CONFIG_EUNKNOWN, and the message names it (the first one in the
 * file). run.base_seed and run.repeat always count as asked for, so a process that never calls
 * config_seed() is not refused for them; only config_seed() checks their values.
 */
int config_finish(struct config *c, const char *process);

/* The message left by the last failing call; "" if none failed. */
const char *config_error(const struct config *c);

#endif /* CLEARSWEEP_CONFIG_H */

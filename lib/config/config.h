// Reads one run's config file of "process.key = value" lines; no QNX calls, nothing allocated
#ifndef CLEARSWEEP_CONFIG_H
#define CLEARSWEEP_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#define CONFIG_OK        0
// A line is not "process.key = value"
#define CONFIG_ESYNTAX  (-1)
// Unknown process prefix, or a key no one asked for
#define CONFIG_EUNKNOWN (-2)
// A value does not parse as the type asked for, or is out of range
#define CONFIG_EVALUE   (-3)
// A required key is absent
#define CONFIG_EMISSING (-4)
// The file could not be read
#define CONFIG_EIO      (-5)
// The file, a line, a key or a value is past the limits below
#define CONFIG_ETOOBIG  (-6)
// The caller passed a bad argument (a programming error)
#define CONFIG_EINVAL   (-7)
// The same key appears twice
#define CONFIG_EDUP     (-8)

// Settings per file
#define CONFIG_MAX_ENTRIES 256
// "process.key" with its final '\0', in bytes
#define CONFIG_MAX_KEY     64
// One value with its final '\0', in bytes
#define CONFIG_MAX_VALUE   256
// The whole file with its final '\0', in bytes
#define CONFIG_MAX_TEXT    16384
// The file name without folders, with its final '\0', in bytes
#define CONFIG_MAX_NAME    128
#define CONFIG_ERR_LEN     320

struct config_entry {
    char key[CONFIG_MAX_KEY];
    char value[CONFIG_MAX_VALUE];
    // Line number in the file, from 1
    int  line;
    // 1 once a config_get_*() call has asked for this key
    int  used;
};

struct config {
    // File name without folders, for messages and the stamp
    char   name[CONFIG_MAX_NAME];
    // The whole file exactly as read, for the stamp
    char   text[CONFIG_MAX_TEXT];
    size_t text_len;
    // Lines in text; a final line without '\n' counts
    int    line_count;
    int    n;
    struct config_entry e[CONFIG_MAX_ENTRIES];
    char   err[CONFIG_ERR_LEN];
};

// The process names a key may start with, NULL-terminated; a misspelt one is refused on load.
extern const char *const config_processes[];

// Takes a path, reads and parses the file into *c (about 90 KB: keep it off the stack).
// Returns a CONFIG_ code with a message in config_error(); one thread at a time (static buffer).
int config_load(struct config *c, const char *path);

// Takes text, parses it as if read from a file called name; returns as config_load().
int config_parse(struct config *c, const char *name, const char *text);

// Each getter takes a known "process.key" and marks it asked for; *out gets def if it is absent.
// Returns CONFIG_EVALUE (out untouched) if it does not parse, CONFIG_EINVAL for a bad key.

// An optional '-' then decimal digits, fitting in int64_t.
int config_get_int(struct config *c, const char *key, int64_t def, int64_t *out);
// A finite decimal number: no "inf", "nan" or hex.
int config_get_double(struct config *c, const char *key, double def, double *out);
// "on" (1) or "off" (0), nothing else.
int config_get_bool(struct config *c, const char *key, int def, int *out);
// Any value; CONFIG_ETOOBIG if it does not fit in out_len bytes with its '\0'.
int config_get_str(struct config *c, const char *key, const char *def, char *out,
                   size_t out_len);

// Writes run.base_seed + run.repeat to *seed; both required, base >= 1 and repeat >= 0 so it is
// never 0. Returns CONFIG_EMISSING if one is absent, CONFIG_EVALUE if out of range.
int config_seed(struct config *c, uint64_t *seed);

// Takes the process name, called after its last getter: a "<process>." or "run." key never asked
// for is CONFIG_EUNKNOWN, so a typo cannot pass silently. The seed keys always count as asked.
int config_finish(struct config *c, const char *process);

// Returns the last failing call's one-line message naming file, line and key; "" if none.
const char *config_error(const struct config *c);

#endif

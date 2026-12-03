/*
 * test_config.c: tests for lib/config.
 *
 * Run by `make test` from the repo root, so the fixture paths below are relative to it.
 */
#include "test.h"
#include "../lib/config/config.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* struct config is about 90 KB, so the tests use one static copy instead of the stack. */
static struct config cfg;

/* 1 if the last error message contains s. */
static int err_has(const char *s)
{
    return strstr(config_error(&cfg), s) != NULL;
}

static void test_good_file(void)
{
    CHECK(config_load(&cfg, "tests/fixtures/config/good.conf") == CONFIG_OK);
    CHECK(strcmp(cfg.name, "good.conf") == 0);   /* folders dropped */
    CHECK(cfg.n == 6);
    CHECK(cfg.line_count == 8);

    uint64_t seed = 0;
    CHECK(config_seed(&cfg, &seed) == CONFIG_OK);
    CHECK(seed == 1002);                          /* 1000 + 2 */

    char method[32];
    CHECK(config_get_str(&cfg, "scand.method", "stopgo", method, sizeof method) == CONFIG_OK);
    CHECK(strcmp(method, "clearsweep") == 0);     /* trailing comment and spaces removed */

    int inherit = 1;
    CHECK(config_get_bool(&cfg, "camd.inheritance", 1, &inherit) == CONFIG_OK);
    CHECK(inherit == 0);

    double load = 0;
    CHECK(config_get_double(&cfg, "inspectd.load_t", 0.0, &load) == CONFIG_OK);
    CHECK(load == 2.0);

    int64_t tiles = 0;                            /* absent: the default is used */
    CHECK(config_get_int(&cfg, "scand.tiles", 20, &tiles) == CONFIG_OK);
    CHECK(tiles == 20);

    CHECK(config_finish(&cfg, "scand") == CONFIG_OK);
    CHECK(config_finish(&cfg, "camd") == CONFIG_OK);
    CHECK(config_finish(&cfg, "inspectd") == CONFIG_OK);
    /* staged.accel_um_s2 was never asked for, so staged's finish refuses it. */
    CHECK(config_finish(&cfg, "staged") == CONFIG_EUNKNOWN);
    CHECK(err_has("good.conf:8: unknown key 'staged.accel_um_s2'"));

    /* The text is kept exactly, for the stamp. */
    CHECK(strncmp(cfg.text, "# Test config", 13) == 0);
    CHECK(cfg.text_len == strlen(cfg.text));
}

/* The task's "Done when": a misspelt key makes lib/config fail with the key's name. */
static void test_misspelt_key(void)
{
    CHECK(config_load(&cfg, "tests/fixtures/config/misspelt-key.conf") == CONFIG_OK);
    uint64_t seed;
    CHECK(config_seed(&cfg, &seed) == CONFIG_OK);
    char method[32];
    CHECK(config_get_str(&cfg, "scand.method", "stopgo", method, sizeof method) == CONFIG_OK);
    CHECK(strcmp(method, "stopgo") == 0);         /* the real key is absent */
    CHECK(config_finish(&cfg, "scand") == CONFIG_EUNKNOWN);
    CHECK(err_has("scand.metod"));
    CHECK(err_has("misspelt-key.conf:4"));
    printf("misspelt key message: %s\n", config_error(&cfg));
}

static void test_misspelt_process(void)
{
    CHECK(config_load(&cfg, "tests/fixtures/config/misspelt-process.conf") == CONFIG_EUNKNOWN);
    CHECK(err_has("scnad.method"));
    CHECK(err_has("misspelt-process.conf:4"));
    printf("misspelt process message: %s\n", config_error(&cfg));
}

static void test_misspelt_run_key(void)
{
    CHECK(config_parse(&cfg, "t.conf", "run.base_seed = 5\nrun.reapeat = 1\n") == CONFIG_OK);
    uint64_t seed;
    CHECK(config_seed(&cfg, &seed) == CONFIG_EMISSING);
    CHECK(err_has("'run.repeat' is missing"));
    CHECK(config_finish(&cfg, "camd") == CONFIG_EUNKNOWN);
    CHECK(err_has("t.conf:2: unknown key 'run.reapeat'"));
}

/* run.base_seed and run.repeat always count as asked for; any other run.* key still does not. */
static void test_seed_keys_always_asked(void)
{
    CHECK(config_parse(&cfg, "t.conf",
                       "run.base_seed = 1\nrun.repeat = 0\ncamd.fps = 30\n") == CONFIG_OK);
    int64_t fps;
    CHECK(config_get_int(&cfg, "camd.fps", 25, &fps) == CONFIG_OK);
    CHECK(config_finish(&cfg, "camd") == CONFIG_OK);      /* config_seed() never called */
    CHECK(config_parse(&cfg, "t.conf",
                       "run.base_seed = 1\nrun.repeat = 0\nrun.label = x\n") == CONFIG_OK);
    CHECK(config_finish(&cfg, "camd") == CONFIG_EUNKNOWN);
    CHECK(err_has("t.conf:3: unknown key 'run.label'"));
}

static void test_other_prefix_ignored(void)
{
    /* focusd's finish only checks focusd.* and run.*; camd.* is camd's business. */
    CHECK(config_parse(&cfg, "t.conf",
                       "run.base_seed = 1\nrun.repeat = 0\ncamd.fps = 30\n") == CONFIG_OK);
    uint64_t seed;
    CHECK(config_seed(&cfg, &seed) == CONFIG_OK);
    CHECK(seed == 1);
    CHECK(config_finish(&cfg, "focusd") == CONFIG_OK);
    CHECK(config_finish(&cfg, "nosuch") == CONFIG_EINVAL);
}

static void test_syntax_errors(void)
{
    CHECK(config_parse(&cfg, "t.conf", "camd.fps 30\n") == CONFIG_ESYNTAX);
    CHECK(err_has("t.conf:1: no '='"));
    CHECK(config_parse(&cfg, "t.conf", "\n\ncamd.fps =\n") == CONFIG_ESYNTAX);
    CHECK(err_has("t.conf:3: empty value for key 'camd.fps'"));
    CHECK(config_parse(&cfg, "t.conf", "camd.fps = # nothing\n") == CONFIG_ESYNTAX);
    CHECK(config_parse(&cfg, "t.conf", "fps = 30\n") == CONFIG_ESYNTAX);
    CHECK(config_parse(&cfg, "t.conf", "camd.a.b = 30\n") == CONFIG_ESYNTAX);
    CHECK(config_parse(&cfg, "t.conf", "camd.FPS = 30\n") == CONFIG_ESYNTAX);
    CHECK(config_parse(&cfg, "t.conf", "camd.1fps = 30\n") == CONFIG_ESYNTAX);
    CHECK(config_parse(&cfg, "t.conf", "camd. fps = 30\n") == CONFIG_ESYNTAX);
    CHECK(config_parse(&cfg, "t.conf", ".fps = 30\n") == CONFIG_ESYNTAX);
    CHECK(config_parse(&cfg, "t.conf", "camd.fps = 30\r\n") == CONFIG_ESYNTAX);
    CHECK(err_has("carriage return"));
    CHECK(config_parse(&cfg, "t.conf", "camd.fps = 30\ncamd.fps = 25\n") == CONFIG_EDUP);
    CHECK(err_has("t.conf:2: key 'camd.fps' already set on line 1"));
}

static void test_layout(void)
{
    /* Comment-only, blank and indented lines; a last line with no '\n' still counts. */
    CHECK(config_parse(&cfg, "t.conf", "# c\n\n\t camd.fps\t=\t30 \n# end") == CONFIG_OK);
    CHECK(cfg.n == 1);
    CHECK(cfg.line_count == 4);
    CHECK(cfg.e[0].line == 3);
    CHECK(config_parse(&cfg, "t.conf", "") == CONFIG_OK);
    CHECK(cfg.n == 0 && cfg.line_count == 0);
    /* A value may contain '=' and spaces inside it. */
    CHECK(config_parse(&cfg, "t.conf", "camd.note = a = b c\n") == CONFIG_OK);
    char s[32];
    CHECK(config_get_str(&cfg, "camd.note", "", s, sizeof s) == CONFIG_OK);
    CHECK(strcmp(s, "a = b c") == 0);
    CHECK(config_get_str(&cfg, "camd.note", "", s, 4) == CONFIG_ETOOBIG);
}

static void test_bad_values(void)
{
    CHECK(config_parse(&cfg, "t.conf",
                       "camd.a = 12x\ncamd.b = 1.5\ncamd.c = 99999999999999999999\n"
                       "camd.d = inf\ncamd.e = nan\ncamd.f = 0x10\ncamd.g = 1e999\n"
                       "camd.h = yes\ncamd.i = -7\ncamd.j = -2.5e-3\ncamd.k = +5\n"
                       "camd.l = -\ncamd.m = -+5\n") == CONFIG_OK);
    int64_t i = 42;
    double d = 42;
    int b = 42;
    CHECK(config_get_int(&cfg, "camd.a", 0, &i) == CONFIG_EVALUE);
    CHECK(err_has("t.conf:1: key 'camd.a'"));
    CHECK(i == 42);                               /* left alone on error */
    CHECK(config_get_int(&cfg, "camd.b", 0, &i) == CONFIG_EVALUE);
    CHECK(config_get_int(&cfg, "camd.c", 0, &i) == CONFIG_EVALUE);
    CHECK(config_get_double(&cfg, "camd.d", 0, &d) == CONFIG_EVALUE);
    CHECK(config_get_double(&cfg, "camd.e", 0, &d) == CONFIG_EVALUE);
    CHECK(config_get_double(&cfg, "camd.f", 0, &d) == CONFIG_EVALUE);
    CHECK(config_get_double(&cfg, "camd.g", 0, &d) == CONFIG_EVALUE);
    CHECK(d == 42);
    CHECK(config_get_bool(&cfg, "camd.h", 0, &b) == CONFIG_EVALUE);
    CHECK(err_has("'yes' is not on or off"));
    CHECK(b == 42);
    /* A leading '+' is refused in whole numbers; so are a lone '-' and "-+". */
    CHECK(config_get_int(&cfg, "camd.k", 0, &i) == CONFIG_EVALUE);
    CHECK(err_has("t.conf:11: key 'camd.k': '+5' is not a whole number"));
    CHECK(config_get_int(&cfg, "camd.l", 0, &i) == CONFIG_EVALUE);
    CHECK(config_get_int(&cfg, "camd.m", 0, &i) == CONFIG_EVALUE);
    CHECK(i == 42);
    CHECK(config_get_int(&cfg, "camd.i", 0, &i) == CONFIG_OK);
    CHECK(i == -7);
    CHECK(config_get_double(&cfg, "camd.j", 0, &d) == CONFIG_OK);
    CHECK(d == -2.5e-3);
    CHECK(config_get_double(&cfg, "camd.b", 0, &d) == CONFIG_OK);   /* 1.5 is a fine double */
    CHECK(d == 1.5);
    /* Every key was asked for (even the bad ones), so finish has nothing to refuse. */
    CHECK(config_finish(&cfg, "camd") == CONFIG_OK);
}

static void test_seed_rules(void)
{
    uint64_t seed = 7;
    CHECK(config_parse(&cfg, "t.conf", "run.base_seed = 0\nrun.repeat = 1\n") == CONFIG_OK);
    CHECK(config_seed(&cfg, &seed) == CONFIG_EVALUE);
    CHECK(config_parse(&cfg, "t.conf", "run.base_seed = 3\nrun.repeat = -1\n") == CONFIG_OK);
    CHECK(config_seed(&cfg, &seed) == CONFIG_EVALUE);
    CHECK(config_parse(&cfg, "t.conf", "run.base_seed = +3\nrun.repeat = 1\n") == CONFIG_OK);
    CHECK(config_seed(&cfg, &seed) == CONFIG_EVALUE);
    CHECK(err_has("'run.base_seed': '+3'"));
    CHECK(config_parse(&cfg, "t.conf", "run.repeat = 1\n") == CONFIG_OK);
    CHECK(config_seed(&cfg, &seed) == CONFIG_EMISSING);
    CHECK(err_has("'run.base_seed' is missing"));
    CHECK(seed == 7);
    /* Largest values: INT64_MAX + INT64_MAX = 2^64 - 2, still fits in a uint64_t. */
    CHECK(config_parse(&cfg, "t.conf", "run.base_seed = 9223372036854775807\n"
                                       "run.repeat = 9223372036854775807\n") == CONFIG_OK);
    CHECK(config_seed(&cfg, &seed) == CONFIG_OK);
    CHECK(seed == UINT64_MAX - 1);
}

static void test_caller_errors(void)
{
    int64_t i;
    CHECK(config_parse(&cfg, "t.conf", "camd.fps = 30\n") == CONFIG_OK);
    CHECK(config_get_int(&cfg, "fps", 0, &i) == CONFIG_EINVAL);
    CHECK(config_get_int(&cfg, "cmad.fps", 0, &i) == CONFIG_EINVAL);
    CHECK(config_get_int(&cfg, "camd.fps", 0, NULL) == CONFIG_EINVAL);
    CHECK(config_load(&cfg, "tests/fixtures/config/no-such-file.conf") == CONFIG_EIO);
    CHECK(err_has("cannot open"));
}

static void test_limits(void)
{
    /* A file one byte over the limit is refused; one at the limit is read. */
    static char big[CONFIG_MAX_TEXT + 1];
    memset(big, '#', CONFIG_MAX_TEXT);
    big[CONFIG_MAX_TEXT] = '\0';
    CHECK(config_parse(&cfg, "t.conf", big) == CONFIG_ETOOBIG);
    big[CONFIG_MAX_TEXT - 1] = '\0';
    CHECK(config_parse(&cfg, "t.conf", big) == CONFIG_OK);

    FILE *f = fopen("build/test_config_big.conf", "wb");
    CHECK(f != NULL);
    if (f != NULL) {
        memset(big, '#', CONFIG_MAX_TEXT);
        fwrite(big, 1, CONFIG_MAX_TEXT, f);
        fclose(f);
        CHECK(config_load(&cfg, "build/test_config_big.conf") == CONFIG_ETOOBIG);
    }

    /* A key of 63 characters fits (64 with the '\0'); 64 does not. */
    char key[CONFIG_MAX_KEY + 1];
    char line[200];
    memcpy(key, "camd.", 5);
    memset(key + 5, 'k', CONFIG_MAX_KEY - 1 - 5);
    key[CONFIG_MAX_KEY - 1] = '\0';                 /* strlen 63 */
    snprintf(line, sizeof line, "%s = 1\n", key);
    CHECK(config_parse(&cfg, "t.conf", line) == CONFIG_OK);
    memset(key + 5, 'k', CONFIG_MAX_KEY - 5);
    key[CONFIG_MAX_KEY] = '\0';                     /* strlen 64 */
    snprintf(line, sizeof line, "%s = 1\n", key);
    CHECK(config_parse(&cfg, "t.conf", line) == CONFIG_ETOOBIG);

    /* CONFIG_MAX_ENTRIES settings fit; one more does not. */
    static char many[CONFIG_MAX_TEXT];
    size_t len = 0;
    for (int k = 0; k <= CONFIG_MAX_ENTRIES; k++)
        len += (size_t)snprintf(many + len, sizeof many - len, "camd.k%d = 1\n", k);
    CHECK(config_parse(&cfg, "t.conf", many) == CONFIG_ETOOBIG);
    char *last = strstr(many, "camd.k256");
    CHECK(last != NULL);
    if (last != NULL)
        *last = '\0';
    CHECK(config_parse(&cfg, "t.conf", many) == CONFIG_OK);
    CHECK(cfg.n == CONFIG_MAX_ENTRIES);
}

int main(void)
{
    test_good_file();
    test_misspelt_key();
    test_misspelt_process();
    test_misspelt_run_key();
    test_seed_keys_always_asked();
    test_other_prefix_ignored();
    test_syntax_errors();
    test_layout();
    test_bad_values();
    test_seed_rules();
    test_caller_errors();
    test_limits();
    return TEST_DONE();
}

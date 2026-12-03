/*
 * test_stamp.c: tests for lib/stamp.
 *
 * Run by `make test` from the repo root. Besides its own checks, it writes one stamped CSV per
 * format into build/stamp-out/ (the Makefile creates the folder); `make test` then runs
 * tools/check_results.py on that folder, which compares the column lists in stamp.h with the
 * tables in docs/results-format.md.
 */
#include "test.h"
#include "../lib/config/config.h"
#include "../lib/stamp/stamp.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static struct config cfg;
static struct stamp_run_info ri;

/* Read a whole file into buf (size len). Returns its length, or -1. */
static long slurp(const char *path, char *buf, size_t len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return -1;
    size_t got = fread(buf, 1, len - 1, f);
    fclose(f);
    buf[got] = '\0';
    return (long)got;
}

static void test_run_info(void)
{
    CHECK(stamp_read_run_info(&ri, "tests/fixtures/run-info.txt") == STAMP_OK);
    CHECK(strcmp(ri.git_commit, "0123456789abcdef0123456789abcdef01234567") == 0);
    CHECK(strcmp(ri.qemu_args, "qemu-system-x86_64 -name test=fixture -enable-kvm") == 0);
    CHECK(strcmp(ri.kvm, "on") == 0);
    CHECK(strcmp(ri.vcpus, "2") == 0);
    CHECK(strcmp(ri.guest_ram_mb, "2048") == 0);
    CHECK(ri.err[0] == '\0');

    static struct stamp_run_info bad;
    const char *good =
        "git_commit = 0123456789abcdef0123456789abcdef01234567\n"
        "qemu_version = v\nqemu_args = a\nhost_cpu = c\nkvm = off\nvcpus = 1\n"
        "guest_ram_mb = 512\n";
    CHECK(stamp_parse_run_info(&bad, good) == STAMP_OK);

    /* Each required key, removed in turn, is reported by name. */
    const char *keys[] = { "git_commit", "qemu_version", "qemu_args", "host_cpu", "kvm",
                           "vcpus", "guest_ram_mb" };
    for (int k = 0; k < 7; k++) {
        char text[512] = "";
        const char *p = good;
        while (*p != '\0') {
            const char *nl = strchr(p, '\n');
            size_t len = (size_t)(nl - p) + 1;
            if (strncmp(p, keys[k], strlen(keys[k])) != 0)
                strncat(text, p, len);
            p += len;
        }
        CHECK(stamp_parse_run_info(&bad, text) == STAMP_ERUNINFO);
        CHECK(strstr(bad.err, keys[k]) != NULL);
    }

    char text[512];
    snprintf(text, sizeof text, "%sextra = 1\n", good);
    CHECK(stamp_parse_run_info(&bad, text) == STAMP_ERUNINFO);
    CHECK(strstr(bad.err, "unknown key 'extra'") != NULL);
    snprintf(text, sizeof text, "%skvm = on\n", good);
    CHECK(stamp_parse_run_info(&bad, text) == STAMP_ERUNINFO);
    CHECK(strstr(bad.err, "'kvm' given twice") != NULL);

    /* Bad values. */
    const char *bad_values[] = {
        "git_commit = 0123456789ABCDEF0123456789abcdef01234567\n",   /* upper case */
        "git_commit = 0123456789abcdef0123456789abcdef0123456\n",    /* 39 characters */
        "git_commit = 0123456789abcdef0123456789abcdef01234567-dirty\n",
        "kvm = yes\n", "vcpus = 0\n", "vcpus = -2\n", "vcpus = two\n", "guest_ram_mb = 00\n",
        "host_cpu =\n",
    };
    for (int k = 0; k < (int)(sizeof bad_values / sizeof bad_values[0]); k++) {
        /* Replace the line for that key in good with the bad one. */
        char key[32];
        sscanf(bad_values[k], "%31s", key);
        char t[512] = "";
        const char *p = good;
        while (*p != '\0') {
            const char *nl = strchr(p, '\n');
            size_t len = (size_t)(nl - p) + 1;
            strncat(t, (strncmp(p, key, strlen(key)) == 0) ? bad_values[k] : p,
                    (strncmp(p, key, strlen(key)) == 0) ? strlen(bad_values[k]) : len);
            p += len;
        }
        int rc = stamp_parse_run_info(&bad, t);
        CHECK(rc == STAMP_ERUNINFO);
        if (rc != STAMP_ERUNINFO)
            fprintf(stderr, "  bad value accepted: %s", bad_values[k]);
    }

    CHECK(stamp_read_run_info(&bad, "tests/fixtures/no-such-run-info.txt") == STAMP_EIO);
}

static void test_columns(void)
{
    CHECK(stamp_columns("no-such-format") == NULL);
    CHECK(stamp_columns(NULL) == NULL);
    CHECK(strcmp(stamp_columns("fault-log"), "t_ns,process,event,scan_pos,detail,value") == 0);
    int n = 0;
    while (stamp_formats[n] != NULL)
        n++;
    CHECK(n == 8);
}

/* The exact stamp for good.conf, worked out from docs/results-format.md by hand. */
static void test_exact_stamp(void)
{
    CHECK(config_load(&cfg, "tests/fixtures/config/good.conf") == CONFIG_OK);
    FILE *f = fopen("build/stamp-out/exact.txt", "wb");
    CHECK(f != NULL);
    if (f == NULL)
        return;
    char err[STAMP_ERR_LEN] = "";
    CHECK(stamp_write(f, STAMP_INSPECTD_BURST, "inspectd", &cfg, &ri, err, sizeof err)
          == STAMP_OK);
    fputs("1,2,3\n", f);
    CHECK(stamp_close(f, STAMP_INSPECTD_BURST, 17, err, sizeof err) == STAMP_OK);
    fclose(f);

    const char *want =
        "# stamp: 1\n"
        "# format: inspectd-burst\n"
        "# writer: inspectd\n"
        "# git_commit: 0123456789abcdef0123456789abcdef01234567\n"
        "# config_file: good.conf\n"
        "# seed: 1002\n"
        "# qemu_version: QEMU emulator version (test fixture)\n"
        "# qemu_args: qemu-system-x86_64 -name test=fixture -enable-kvm\n"
        "# host_cpu: test fixture CPU\n"
        "# kvm: on\n"
        "# vcpus: 2\n"
        "# guest_ram_mb: 2048\n"
        "# config_lines: 8\n"
        "# config: # Test config for tests/test_config.c and tests/test_stamp.c. Not a real "
        "condition.\n"
        "# config: run.base_seed = 1000\n"
        "# config: run.repeat    = 2\n"
        "# config:\n"
        "# config: scand.method  = clearsweep   # the method under test\n"
        "# config: camd.inheritance = off\n"
        "# config: inspectd.load_t  = 2.0\n"
        "# config: staged.accel_um_s2 = 100\n"
        "seq,t_start_ns,t_end_ns\n"
        "1,2,3\n"
        "# pings: 17\n";
    char got[4096];
    CHECK(slurp("build/stamp-out/exact.txt", got, sizeof got) > 0);
    CHECK(strcmp(got, want) == 0);
    if (strcmp(got, want) != 0)
        fprintf(stderr, "--- got:\n%s--- want:\n%s", got, want);
}

/* A config whose last line has no '\n' still gives one "# config:" line per line. */
static void test_no_final_newline(void)
{
    CHECK(config_parse(&cfg, "x.conf", "run.base_seed = 1\n\nrun.repeat = 0") == CONFIG_OK);
    FILE *f = fopen("build/stamp-out/nonl.txt", "wb");
    CHECK(f != NULL);
    if (f == NULL)
        return;
    char err[STAMP_ERR_LEN];
    CHECK(stamp_write(f, STAMP_FAULT_LOG, "superd", &cfg, &ri, err, sizeof err) == STAMP_OK);
    fclose(f);
    char got[4096];
    CHECK(slurp("build/stamp-out/nonl.txt", got, sizeof got) > 0);
    CHECK(strstr(got, "# config_lines: 3\n# config: run.base_seed = 1\n# config:\n"
                      "# config: run.repeat = 0\nt_ns,") != NULL);
}

/* Errors write nothing. */
static void test_errors(void)
{
    char err[STAMP_ERR_LEN];
    FILE *f = fopen("build/stamp-out/errors.txt", "wb");
    CHECK(f != NULL);
    if (f == NULL)
        return;
    CHECK(config_load(&cfg, "tests/fixtures/config/good.conf") == CONFIG_OK);
    CHECK(stamp_write(f, "no-such-format", "x", &cfg, &ri, err, sizeof err) == STAMP_EINVAL);
    CHECK(strstr(err, "unknown format 'no-such-format'") != NULL);
    CHECK(stamp_write(f, STAMP_FAULT_LOG, "", &cfg, &ri, err, sizeof err) == STAMP_EINVAL);
    CHECK(stamp_write(f, STAMP_FAULT_LOG, "a\nb", &cfg, &ri, err, sizeof err) == STAMP_EINVAL);
    CHECK(stamp_write(NULL, STAMP_FAULT_LOG, "x", &cfg, &ri, err, sizeof err) == STAMP_EINVAL);

    static struct stamp_run_info empty;
    memset(&empty, 0, sizeof empty);
    CHECK(stamp_write(f, STAMP_FAULT_LOG, "x", &cfg, &empty, err, sizeof err) == STAMP_EINVAL);

    CHECK(config_parse(&cfg, "noseed.conf", "camd.fps = 30\n") == CONFIG_OK);
    CHECK(stamp_write(f, STAMP_FAULT_LOG, "x", &cfg, &ri, err, sizeof err) == STAMP_ESEED);
    CHECK(strstr(err, "run.base_seed") != NULL);

    long pos = ftell(f);
    fclose(f);
    CHECK(pos == 0);

    /* A write that fails (Linux's /dev/full refuses every write) is reported. */
    FILE *full = fopen("/dev/full", "wb");
    if (full != NULL) {
        CHECK(config_load(&cfg, "tests/fixtures/config/good.conf") == CONFIG_OK);
        CHECK(stamp_write(full, STAMP_FAULT_LOG, "x", &cfg, &ri, err, sizeof err) == STAMP_EIO);
        fclose(full);
    }
}

/* The closing line: a count, "none" only for bench-request, and nothing on a bad argument. */
static void test_close(void)
{
    char err[STAMP_ERR_LEN];
    FILE *f = fopen("build/stamp-out/close.txt", "wb");
    CHECK(f != NULL);
    if (f == NULL)
        return;
    CHECK(stamp_close(f, STAMP_FOCUSD_SWEEP, STAMP_PINGS_NONE, err, sizeof err) == STAMP_EINVAL);
    CHECK(strstr(err, "only for bench-request, not focusd-sweep") != NULL);
    CHECK(stamp_close(f, STAMP_FOCUSD_SWEEP, -2, err, sizeof err) == STAMP_EINVAL);
    CHECK(strstr(err, "negative ping count -2") != NULL);
    CHECK(stamp_close(f, "no-such-format", 0, err, sizeof err) == STAMP_EINVAL);
    CHECK(stamp_close(NULL, STAMP_FOCUSD_SWEEP, 0, err, sizeof err) == STAMP_EINVAL);
    CHECK(ftell(f) == 0);
    CHECK(stamp_close(f, STAMP_FOCUSD_SWEEP, 0, err, sizeof err) == STAMP_OK);
    CHECK(stamp_close(f, STAMP_BENCH_REQUEST, STAMP_PINGS_NONE, err, sizeof err) == STAMP_OK);
    CHECK(stamp_close(f, STAMP_FAULT_LOG, INT64_MAX, err, sizeof err) == STAMP_OK);
    fclose(f);
    char got[256];
    CHECK(slurp("build/stamp-out/close.txt", got, sizeof got) > 0);
    CHECK(strcmp(got, "# pings: 0\n# pings: none\n# pings: 9223372036854775807\n") == 0);

    FILE *full = fopen("/dev/full", "wb");
    if (full != NULL) {
        CHECK(stamp_close(full, STAMP_FAULT_LOG, 5, err, sizeof err) == STAMP_EIO);
        fclose(full);
    }
}

/*
 * One CSV per format in build/stamp-out/csv/, with the stamp, two rows of the right width
 * and the closing line.
 * `make test` runs tools/check_results.py on that folder.
 */
static void test_write_every_format(void)
{
    for (int i = 0; stamp_formats[i] != NULL; i++) {
        CHECK(config_load(&cfg, "tests/fixtures/config/good.conf") == CONFIG_OK);
        char path[256];
        snprintf(path, sizeof path, "build/stamp-out/csv/%s.csv", stamp_formats[i]);
        FILE *f = fopen(path, "wb");
        CHECK(f != NULL);
        if (f == NULL)
            continue;
        char err[STAMP_ERR_LEN];
        CHECK(stamp_write(f, stamp_formats[i], "test_stamp", &cfg, &ri, err, sizeof err)
              == STAMP_OK);
        /* Rows: "1,2,...,n" and then the same width with every field empty. */
        const char *cols = stamp_columns(stamp_formats[i]);
        int ncols = 1;
        for (const char *p = cols; *p != '\0'; p++)
            ncols += (*p == ',');
        for (int c = 1; c <= ncols; c++)
            fprintf(f, "%d%s", c, c < ncols ? "," : "\n");
        for (int c = 1; c < ncols; c++)
            fputc(',', f);
        fputc('\n', f);
        /* The benchmark runs without superd, so its file closes with "none". */
        int64_t pings = (strcmp(stamp_formats[i], STAMP_BENCH_REQUEST) == 0)
                        ? STAMP_PINGS_NONE : 3;
        CHECK(stamp_close(f, stamp_formats[i], pings, err, sizeof err) == STAMP_OK);
        CHECK(fclose(f) == 0);
    }
}

int main(void)
{
    test_run_info();
    test_columns();
    test_exact_stamp();
    test_no_final_newline();
    test_errors();
    test_close();
    test_write_every_format();
    return TEST_DONE();
}

/*
 * bench/client.c: the benchmark's high-priority client, a stand-in for focusd.
 *
 *     client -c <config file> -a <address file> -r <run-info.txt> -o <output CSV>
 *
 * Priority 50 (SCHED_FIFO), pinned to core 0. It reads the server's address ("<pid> <chid>")
 * from the address file, connects, then sends bench.requests requests, one every T = 33.3 ms.
 * Before each send it sets a TimerTimeout() deadline of bench.deadline_ms. It records when each
 * request was sent, when the send returned, and whether it was answered, timed out or failed.
 *
 * Rows stay in memory while requests are being sent (nothing touches the disk mid-run). After
 * the last request it writes them as a stamped CSV in the `bench-request` format
 * (docs/results-format.md), through a temporary file renamed into place. The `server_prio`
 * column is the priority the server's reply says it ran at while working (answered requests
 * only), so the CSV itself shows whether inheritance happened.
 *
 * Its own checks: no row's reply time is before its send time, and no request ended in an error other than a
 * timeout (an error means the server is gone, so the run is broken). If any check fails it
 * writes no CSV, prints how many failed and exits 1.
 *
 * QNX calls (com.qnx.doc.neutrino.lib_ref/topic/...), besides those in bench.h:
 *   ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL, 0)
 *                         c/connectattach.html: connect to the server's channel. Returns a
 *                         connection ID (coid) to send on. _NTO_SIDE_CHANNEL keeps it out of the
 *                         file-descriptor numbers, as the page recommends.
 *   TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL)
 *                         t/timertimeout.html: a deadline for the next blocking kernel call:
 *                         if this thread is still waiting to be received (SEND-blocked) or
 *                         waiting for the reply (REPLY-blocked) ns nanoseconds from now, the
 *                         call fails with ETIMEDOUT. NULL for the event means "just unblock".
 *                         The timeout is relative to the TimerTimeout() call, is one-shot, and
 *                         is cleared by the next kernel call, so it is set right before MsgSend().
 *   MsgSend(coid, smsg, sbytes, rmsg, rbytes)
 *                         m/msgsend.html: send a message and wait for the reply. Returns the
 *                         server's status, or -1 with errno (ETIMEDOUT, or ESRCH if the server
 *                         died, EBADF if the connection is gone).
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <unistd.h>

#include "../lib/stamp/stamp.h"
#include "bench.h"

static struct config cfg;
static struct stamp_run_info ri;

/* One request's record; becomes one CSV row. */
struct row {
    int64_t t_send_ns;
    int64_t t_reply_ns;
    int     outcome;        /* 0 ok, 1 timeout, 2 error */
    int     err;            /* errno, if not ok */
    int     server_prio;    /* the server's priority while working, from the reply (ok only) */
};

static const char *const outcome_name[] = { "ok", "timeout", "error" };

/* Wait up to 10 s for the server's address file, then read "<pid> <chid>". */
static int read_address(const char *path, int *pid, int *chid)
{
    for (int tries = 0; tries < 100; tries++) {
        FILE *f = fopen(path, "r");
        if (f) {
            int n = fscanf(f, "%d %d", pid, chid);
            fclose(f);
            if (n == 2)
                return 0;
        }
        bench_sleep_ns(100000000);  /* 100 ms */
    }
    return -1;
}

static int write_csv(const char *path, const struct row *rows, long n)
{
    char tmp[512], err[STAMP_ERR_LEN];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp)
        return -1;
    FILE *f = fopen(tmp, "w");
    if (!f) {
        perror("client: fopen");
        return -1;
    }
    int rc = stamp_write(f, STAMP_BENCH_REQUEST, "bench-client", &cfg, &ri, err, sizeof err);
    for (long i = 0; rc == STAMP_OK && i < n; i++) {
        const struct row *r = &rows[i];
        char prio[16] = "";   /* server_prio: only for answered requests */
        if (r->outcome == 0)
            snprintf(prio, sizeof prio, "%d", r->server_prio);
        if (fprintf(f, "%ld,%lld,%lld,%s,%s,%s\n", i + 1, (long long)r->t_send_ns,
                    (long long)r->t_reply_ns, outcome_name[r->outcome],
                    r->outcome == 0 ? "" : bench_errname(r->err), prio) < 0) {
            snprintf(err, sizeof err, "write failed");
            rc = STAMP_EIO;
        }
    }
    if (rc == STAMP_OK)
        rc = stamp_close(f, STAMP_BENCH_REQUEST, STAMP_PINGS_NONE, err, sizeof err);
    if (fclose(f) != 0 && rc == STAMP_OK) {
        snprintf(err, sizeof err, "close failed");
        rc = STAMP_EIO;
    }
    if (rc != STAMP_OK || rename(tmp, path) != 0) {
        fprintf(stderr, "client: cannot write %s: %s\n", path, rc != STAMP_OK ? err : "rename");
        remove(tmp);
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *conf = NULL, *addr = NULL, *runinfo = NULL, *out = NULL;
    struct bench_settings s;
    int opt;

    while ((opt = getopt(argc, argv, "c:a:r:o:")) != -1) {
        if (opt == 'c') conf = optarg;
        else if (opt == 'a') addr = optarg;
        else if (opt == 'r') runinfo = optarg;
        else if (opt == 'o') out = optarg;
        else conf = NULL, optind = argc;
    }
    if (!conf || !addr || !runinfo || !out || optind != argc) {
        fprintf(stderr, "usage: client -c <config file> -a <address file> -r <run-info.txt> "
                "-o <output CSV>\n");
        return 2;
    }
    /* Everything that can fail before the run is checked first. */
    if (bench_load(&cfg, conf, &s) != 0)
        return 1;
    if (stamp_read_run_info(&ri, runinfo) != STAMP_OK) {
        fprintf(stderr, "client: %s\n", ri.err);
        return 1;
    }
    struct row *rows = calloc((size_t)s.requests, sizeof *rows);
    if (!rows) {
        fprintf(stderr, "client: out of memory for %lld rows\n", (long long)s.requests);
        return 1;
    }

    int pid, chid;
    if (read_address(addr, &pid, &chid) != 0) {
        fprintf(stderr, "client: no server address in %s after 10 s\n", addr);
        return 1;
    }
    int coid = ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        perror("client: ConnectAttach");
        return 1;
    }
    if (bench_pin(BENCH_CPU_MASK, NULL) != 0) {
        perror("client: ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET)");
        return 1;
    }
    if (bench_set_fifo(BENCH_PRIO_CLIENT) != 0) {
        perror("client: sched_setscheduler");
        return 1;
    }
    printf("client: priority %d, runmask 0x%x, %lld requests every %.3f ms, deadline %.3f ms, "
           "server pid %d chid %d\n", bench_cur_priority(), bench_runmask(),
           (long long)s.requests, BENCH_PERIOD_NS / 1e6, s.deadline_ms, pid, chid);
    fflush(stdout);

    const uint64_t deadline_ns = (uint64_t)(s.deadline_ms * 1e6 + 0.5);
    /* Request k is due at t_start + k*T. If a request is late (a long wait before it), the next
     * one is sent at once rather than skipped, so every request is counted. */
    const int64_t t_start = bench_now_ns() + BENCH_PERIOD_NS;
    for (long i = 0; i < s.requests; i++) {
        bench_sleep_until(t_start + (int64_t)i * BENCH_PERIOD_NS);
        struct bench_msg msg = { .type = BENCH_MSG_REQUEST, .seq = (uint32_t)(i + 1) };
        struct bench_reply rep = { 0, -1 };
        struct row *r = &rows[i];

        r->t_send_ns = bench_now_ns();
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL,
                     &deadline_ns, NULL);
        long st = MsgSend(coid, &msg, sizeof msg, &rep, sizeof rep);
        r->t_reply_ns = bench_now_ns();
        if (st == -1) {
            r->err = errno;
            r->outcome = (r->err == ETIMEDOUT) ? 1 : 2;
        } else if (rep.seq != msg.seq) {
            r->err = EBADMSG;   /* a reply to another request: should never happen */
            r->outcome = 2;
        } else {
            r->outcome = 0;
            r->server_prio = rep.cur_priority;
        }
    }

    /* Summary, and the client's own checks. */
    long n_ok = 0, n_timeout = 0, n_error = 0;
    static long by_prio[256];
    for (long i = 0; i < s.requests; i++) {
        if (rows[i].outcome == 0) {
            n_ok++;
            if (rows[i].server_prio >= 0 && rows[i].server_prio < 256)
                by_prio[rows[i].server_prio]++;
        } else if (rows[i].outcome == 1) {
            n_timeout++;
        } else {
            n_error++;
            if (n_error <= 5)
                fprintf(stderr, "client: request %ld failed: %s (errno %d)\n", i + 1,
                        bench_errname(rows[i].err), rows[i].err);
        }
    }
    printf("client: %lld sent, %ld ok, %ld timed out, %ld errors\n", (long long)s.requests,
           n_ok, n_timeout, n_error);
    for (int p = 0; p < 256; p++)
        if (by_prio[p])
            printf("client: %ld replies say the server worked at priority %d\n", by_prio[p], p);

    int failed = 0;
    long backwards = 0;
    for (long i = 0; i < s.requests; i++)
        if (rows[i].t_reply_ns < rows[i].t_send_ns)
            backwards++;
    if (backwards > 0) {
        fprintf(stderr, "client: %ld rows reply before they were sent\n", backwards);
        failed++;
    }
    if (n_error > 0)
        failed++;
    if (failed) {
        printf("client: %d check(s) failed; no CSV written\n", failed);
        return 1;
    }
    if (write_csv(out, rows, (long)s.requests) != 0)
        return 1;
    printf("client: wrote %s\n", out);
    return 0;
}

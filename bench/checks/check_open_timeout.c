/*
 * bench/checks/check_open_timeout.c: does a TimerTimeout() set just before open() cover the
 * message open() sends to the server?
 *
 * Plan ("Every call to camd has a deadline"): TimerTimeout() is set before every message to
 * camd, open() included, so "a camd that hangs between sweeps or during a reconnect cannot hold
 * a client"; "the priority micro-benchmark confirms that a timeout set before open() covers the
 * message open() sends".
 *
 * A child process runs a small resource manager at /dev/cs-check-open (checks.h). Three cases,
 * each with a 500 ms TimerTimeout() deadline and a fresh child:
 *   A. open() while the server has registered its path but not yet started receiving (it waits
 *      2 s first): the open message waits to be received (SEND-blocked). The plan expects
 *      ETIMEDOUT after about 500 ms.
 *   B. open() while the server receives the open message and then takes 2 s to answer it
 *      (REPLY-blocked). The channel has _NTO_CHF_UNBLOCK, so by the TimerTimeout page the client
 *      stays blocked until the reply whatever the deadline (see check_unblock); recorded for
 *      the plan's worst case, not compared.
 *   C. for contrast, a devctl() on an already open file, while the server is busy with another
 *      client's devctl() for 2 s (SEND-blocked): devctl() is one message, so the deadline
 *      should free it with ETIMEDOUT after about 500 ms.
 * The server always answers after 2 s, so a deadline that does not work shows as a wait of
 * about 2 s, not as a hang.
 *
 * QNX calls (com.qnx.doc.neutrino.lib_ref/topic/...), besides bench.h and checks.h:
 *   TimerTimeout()   t/timertimeout.html: "When you call TimerTimeout() followed by any kernel
 *                    call, regardless of whether the call has blocked, the timer is cleared."
 *                    That is what this check is about: open() is a library function that may
 *                    make more than one kernel call (it first asks the process manager which
 *                    server owns the path).
 *   open(), close()  o/open.html, c/close.html: open a path; for a resource manager, the
 *                    library sends it an "open" (connect) message and waits for the answer.
 *   devctl()         d/devctl.html: send a device command as one message; returns EOK or an
 *                    error number (not -1/errno).
 *   _DCMD_MISC, __DIOT()  <devctl.h>: build a device-command number.
 */
#include <devctl.h>

#include "checks.h"

#define PATH        "/dev/cs-check-open"
#define DEADLINE_NS 500000000   /* 500 ms */
#define HOLD_NS     2000000000  /* the server's 2 s wait */
#define DCMD_CHECK  __DIOT(_DCMD_MISC, 0x51, int)

/* Open handler for case B: hold the open message for 2 s, then do the normal open. */
static int slow_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra)
{
    bench_sleep_ns(HOLD_NS);
    return iofunc_open_default(ctp, msg, handle, extra);
}

/* devctl handler for case C: hold each request for 2 s, then answer EOK. */
static int slow_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    (void)ctp; (void)msg; (void)ocb;
    bench_sleep_ns(HOLD_NS);
    return EOK;
}

struct timed { int64_t t_start, t_end; int rc, err; };

static void timed_open(struct timed *r)
{
    const uint64_t deadline = DEADLINE_NS;
    r->t_start = bench_now_ns();
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &deadline, NULL);
    r->rc = open(PATH, O_RDWR);
    r->err = r->rc == -1 ? errno : 0;
    r->t_end = bench_now_ns();
    if (r->rc >= 0)
        close(r->rc);
}

static void print_timed(const char *label, const struct timed *r, int is_devctl)
{
    printf("  %s: returned after %.1f ms: %s\n", label, ms_since(r->t_start, r->t_end),
           is_devctl ? (r->rc == EOK ? "EOK" : bench_errname(r->rc))
                     : (r->rc >= 0 ? "opened" : bench_errname(r->err)));
}

/* Case C's other client: a devctl() the server holds for 2 s. */
static void *busy_client(void *p)
{
    int fd = *(int *)p;
    int v = 0;
    devctl(fd, DCMD_CHECK, &v, sizeof v, NULL);
    return NULL;
}

int main(void)
{
    struct timed a, b, c;
    printf("CHECK open_timeout: a TimerTimeout() set just before open() covers open()'s message "
           "(deadline %d ms; the server answers after %d ms)\n", DEADLINE_NS / 1000000,
           (int)(HOLD_NS / 1000000));

    /* A: the server is not receiving yet. */
    pid_t pid = start_resmgr_child(PATH, NULL, NULL, HOLD_NS);
    if (pid == -1) {
        fprintf(stderr, "could not start the resource manager\n");
        return 1;
    }
    timed_open(&a);
    stop_child(pid);
    print_timed("A. open(), server not receiving yet (SEND-blocked)", &a, 0);

    /* B: the server holds the open message. */
    pid = start_resmgr_child(PATH, slow_open, NULL, 0);
    if (pid == -1)
        return 1;
    timed_open(&b);
    stop_child(pid);
    print_timed("B. open(), server holds the open message (REPLY-blocked)", &b, 0);

    /* C: devctl() while the server is busy with another client's devctl(). */
    pid = start_resmgr_child(PATH, NULL, slow_devctl, 0);
    if (pid == -1)
        return 1;
    int fd1 = open(PATH, O_RDWR), fd2 = open(PATH, O_RDWR);
    if (fd1 == -1 || fd2 == -1) {
        perror("open for case C");
        stop_child(pid);
        return 1;
    }
    pthread_t t;
    if (pthread_create(&t, NULL, busy_client, &fd1) != EOK) {
        stop_child(pid);
        return 1;
    }
    bench_sleep_ns(100000000);   /* 100 ms: the server is now holding the other devctl() */
    const uint64_t deadline = DEADLINE_NS;
    int v = 0;
    c.t_start = bench_now_ns();
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &deadline, NULL);
    c.rc = devctl(fd2, DCMD_CHECK, &v, sizeof v, NULL);
    c.t_end = bench_now_ns();
    pthread_join(t, NULL);
    close(fd1);
    close(fd2);
    stop_child(pid);
    print_timed("C. devctl(), server busy with another client (SEND-blocked)", &c, 1);

    double wa = ms_since(a.t_start, a.t_end);
    printf("  => the deadline before open() %s open()'s message\n",
           (a.rc == -1 && a.err == ETIMEDOUT && wa < DEADLINE_NS / 1e6 + 50) ? "covered"
                                                                          : "did NOT cover");
    check_result(a.rc == -1 && a.err == ETIMEDOUT && wa < DEADLINE_NS / 1e6 + 50,
                 "case A: open() was not freed with ETIMEDOUT at the deadline");
    return 0;
}

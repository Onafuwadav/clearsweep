/*
 * bench/checks/check_server_death.c: which error codes does a client get when its server dies?
 *
 * Plan ("Camera crash" step 1; "Clients reconnect only when camd is gone"): when camd dies, "the
 * kernel unblocks any client waiting on it, so focusd's CAPTURE_LATEST returns an error at once";
 * "the exact server-gone error codes are named once the priority micro-benchmark finds them".
 * The MsgSend page lists ESRCH: "The server died while the calling thread was SEND-blocked or
 * REPLY-blocked", and EBADF: "The connection indicated by coid is no longer connected to a
 * channel".
 *
 * Setup like camd and focusd: a child process runs a resource manager at /dev/cs-check-death;
 * this process opens it and sends devctl() commands, each with a 5 s TimerTimeout() deadline (so
 * a missed death shows as ETIMEDOUT, not a hang). The server's devctl handler tells this process
 * it has the request, then never replies (a hung camd).
 *   1. thread X sends a devctl(); the server receives it and holds it: X is REPLY-blocked;
 *   2. thread Y sends a devctl() on its own connection; the server is busy, so Y is
 *      SEND-blocked (both states are read back from the process manager before the kill);
 *   3. the server is killed with SIGKILL; X's and Y's devctl() results and how long after the
 *      kill they returned are recorded;
 *   4. afterwards: another devctl() on X's file descriptor, close() of it, and a new open() of
 *      the path, as the reconnect rule would do.
 *
 * QNX calls (com.qnx.doc.neutrino.lib_ref/topic/...), besides bench.h and checks.h:
 *   devctl()          d/devctl.html: returns EOK or an error number directly (not -1/errno).
 *   TimerTimeout()    t/timertimeout.html: the 5 s deadline on each devctl() (one message).
 *   open(), close()   o/open.html, c/close.html.
 *   kill(pid, SIGKILL)  k/kill.html: end the server at once; it cannot catch SIGKILL.
 *   pause()           p/pause.html: wait until a signal arrives; here, forever (the hang).
 *   pthread_self()    p/pthread_self.html: the calling thread's ID, to look up its state.
 */
#include <devctl.h>

#include "checks.h"

#define PATH        "/dev/cs-check-death"
#define DCMD_CHECK  __DIOT(_DCMD_MISC, 0x52, int)
#define DEADLINE_NS 5000000000ull   /* 5 s */

static int received_fd = -1;    /* the server writes one byte here when it holds a request */

/* The server's devctl handler: report the request, then hang (never reply). */
static int hang_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    (void)ctp; (void)msg; (void)ocb;
    char one = 1;
    if (write(received_fd, &one, 1) != 1)
        _exit(1);
    for (;;)
        pause();
}

struct sender {
    int fd;
    volatile pthread_t tid;
    int64_t t_end;
    int rc;
};

static int timed_devctl(int fd)
{
    const uint64_t deadline = DEADLINE_NS;
    int v = 0;
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &deadline, NULL);
    return devctl(fd, DCMD_CHECK, &v, sizeof v, NULL);
}

static void *sender_thread(void *p)
{
    struct sender *s = p;
    s->tid = pthread_self();
    s->rc = timed_devctl(s->fd);
    s->t_end = bench_now_ns();
    return NULL;
}

int main(void)
{
    printf("CHECK server_death: the error codes a client gets when its server dies\n");

    int p[2];
    if (pipe(p) != 0) {
        perror("pipe");
        return 1;
    }
    received_fd = p[1];   /* inherited by the child through fork() in start_resmgr_child() */
    pid_t pid = start_resmgr_child(PATH, NULL, hang_devctl, 0);
    if (pid == -1) {
        fprintf(stderr, "could not start the resource manager\n");
        return 1;
    }
    close(p[1]);

    struct sender x = { .fd = open(PATH, O_RDWR) }, y = { .fd = open(PATH, O_RDWR) };
    if (x.fd == -1 || y.fd == -1) {
        perror("open");
        stop_child(pid);
        return 1;
    }
    pthread_t tx, ty;
    char c;
    if (pthread_create(&tx, NULL, sender_thread, &x) != EOK || read(p[0], &c, 1) != 1) {
        fprintf(stderr, "thread X could not reach the server\n");
        stop_child(pid);
        return 1;
    }
    if (pthread_create(&ty, NULL, sender_thread, &y) != EOK) {
        stop_child(pid);
        return 1;
    }
    bench_sleep_ns(200000000);   /* 200 ms: Y is now waiting to be received */

    procfs_status sx, sy;
    int rx = thread_status(getpid(), x.tid, &sx), ry = thread_status(getpid(), y.tid, &sy);
    printf("  before the kill: thread X is %s, thread Y is %s\n",
           rx == EOK ? state_name(sx.state) : "unknown", ry == EOK ? state_name(sy.state)
                                                                  : "unknown");

    int64_t t_kill = bench_now_ns();
    kill(pid, SIGKILL);
    pthread_join(tx, NULL);
    pthread_join(ty, NULL);
    waitpid(pid, NULL, 0);
    printf("  server killed (SIGKILL):\n");
    printf("    X (was REPLY-blocked): devctl() returned %s (%d), %.2f ms after the kill\n",
           bench_errname(x.rc), x.rc, ms_since(t_kill, x.t_end));
    printf("    Y (was SEND-blocked):  devctl() returned %s (%d), %.2f ms after the kill\n",
           bench_errname(y.rc), y.rc, ms_since(t_kill, y.t_end));

    int again = timed_devctl(x.fd);
    printf("  afterwards, devctl() on the same file descriptor: %s (%d)\n", bench_errname(again),
           again);
    int cl = close(x.fd);
    int cl_err = cl == -1 ? errno : 0;
    printf("  close() of it: %s\n", cl == 0 ? "0 (ok)" : bench_errname(cl_err));
    close(y.fd);
    int fd = open(PATH, O_RDWR);
    int op_err = fd == -1 ? errno : 0;
    printf("  open(\"%s\") again, no server running: %s\n", PATH,
           fd >= 0 ? "opened (unexpected)" : bench_errname(op_err));
    if (fd >= 0)
        close(fd);

    int ok = rx == EOK && sx.state == STATE_REPLY && ry == EOK && sy.state == STATE_SEND &&
             x.rc != EOK && x.rc != ETIMEDOUT && y.rc != EOK && y.rc != ETIMEDOUT &&
             ms_since(t_kill, x.t_end) < 100 && ms_since(t_kill, y.t_end) < 100;
    printf("  => server-gone codes: REPLY-blocked %s, SEND-blocked %s, later calls on the old "
           "file descriptor %s\n", bench_errname(x.rc), bench_errname(y.rc),
           bench_errname(again));
    check_result(ok, "a client was not freed with an error at once when the server died");
    return 0;
}

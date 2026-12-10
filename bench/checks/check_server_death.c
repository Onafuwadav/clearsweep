// Check: which errors does a SEND- or REPLY-blocked client get when its server dies?

#include <devctl.h>

#include "checks.h"

#define PATH        "/dev/cs-check-death"
#define DCMD_CHECK  __DIOT(_DCMD_MISC, 0x52, int)
// 5 s
#define DEADLINE_NS 5000000000ull

// the server writes one byte here when it holds a request
static int received_fd = -1;

// The server's devctl handler: report the request, then hang (never reply).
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

// 1 once a TimerTimeout() has failed: the check then fails. Set by sender threads before main()
// joins them.
static int timer_failed;

// Returns devctl()'s result, or TimerTimeout()'s error number without sending.
static int timed_devctl(int fd)
{
    const uint64_t deadline = DEADLINE_NS;
    int v = 0;
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &deadline,
                     NULL) == -1) {
        timer_failed = 1;
        return errno;
    }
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
    // inherited by the child through fork() in start_resmgr_child()
    received_fd = p[1];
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
    // 200 ms: Y is now waiting to be received
    bench_sleep_ns(200000000);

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
    if (timer_failed) {
        fprintf(stderr, "TimerTimeout() failed, so a devctl() was not sent\n");
        return 1;
    }
    check_result(ok, "a client was not freed with an error at once when the server died");
    return 0;
}

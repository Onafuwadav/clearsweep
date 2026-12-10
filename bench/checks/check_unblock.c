// Check: TimerTimeout() on an _NTO_CHF_UNBLOCK channel, SEND- and REPLY-blocked clients.

#include "checks.h"

// the slow server takes 300 ms per request
#define SERVER_WORK_NS 300000000
// each client's TimerTimeout() deadline: 100 ms
#define DEADLINE_NS    100000000
// client B sends 50 ms after client A
#define B_DELAY_NS      50000000
#define MSG_QUIT        99

static int64_t t0;
static int chid;
// 1 once a client's TimerTimeout() has failed; set before run_case() joins the client
static int timer_failed;

struct client {
    char name;
    int64_t delay_ns;
    int64_t t_send, t_done;
    long rc;
    int err;
};

struct server_log {
    int n;
    struct { int64_t t; char what[96]; } e[16];
};
static struct server_log slog;

static void log_event(const char *what)
{
    if (slog.n < 16) {
        slog.e[slog.n].t = bench_now_ns();
        snprintf(slog.e[slog.n].what, sizeof slog.e[slog.n].what, "%s", what);
        slog.n++;
    }
}

static void *server_thread(void *p)
{
    (void)p;
    union { char who; struct _pulse pulse; } in;
    char line[96];
    for (;;) {
        rcvid_t rcvid = MsgReceive(chid, &in, sizeof in, NULL);
        if (rcvid == -1)
            return NULL;
        if (rcvid == 0) {
            snprintf(line, sizeof line, "server received a pulse, code %d%s",
                     in.pulse.code,
                     in.pulse.code == _PULSE_CODE_UNBLOCK ? " (_PULSE_CODE_UNBLOCK)" : "");
            log_event(line);
            continue;
        }
        if (in.who == MSG_QUIT) {
            MsgReply(rcvid, EOK, NULL, 0);
            return NULL;
        }
        snprintf(line, sizeof line, "server received client %c's message", in.who);
        log_event(line);
        bench_sleep_ns(SERVER_WORK_NS);
        int r = MsgReply(rcvid, EOK, NULL, 0);
        snprintf(line, sizeof line, "server replied to client %c: MsgReply() %s", in.who,
                 r == 0 ? "succeeded" : bench_errname(errno));
        log_event(line);
    }
}

static void *client_thread(void *p)
{
    struct client *c = p;
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        c->rc = -2;
        return NULL;
    }
    bench_sleep_until(t0 + c->delay_ns);
    const uint64_t deadline = DEADLINE_NS;
    c->t_send = bench_now_ns();
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &deadline,
                     NULL) == -1) {
        // Not sent without its deadline
        c->rc = -1;
        c->err = errno;
        timer_failed = 1;
    } else {
        c->rc = MsgSend(coid, &c->name, 1, NULL, 0);
        c->err = c->rc == -1 ? errno : 0;
    }
    c->t_done = bench_now_ns();
    ConnectDetach(coid);
    return NULL;
}

// Run one case; fills a and b. Returns 0, or -1 if a call failed.
static int run_case(unsigned flags, struct client *a, struct client *b)
{
    memset(&slog, 0, sizeof slog);
    chid = ChannelCreate(flags);
    if (chid == -1) {
        perror("ChannelCreate");
        return -1;
    }
    *a = (struct client){ .name = 'A', .delay_ns = 0 };
    *b = (struct client){ .name = 'B', .delay_ns = B_DELAY_NS };
    pthread_t ts, ta, tb;
    // start 20 ms from now, once every thread is ready
    t0 = bench_now_ns() + 20000000;
    if (pthread_create(&ts, NULL, server_thread, NULL) != EOK ||
        pthread_create(&ta, NULL, client_thread, a) != EOK ||
        pthread_create(&tb, NULL, client_thread, b) != EOK) {
        fprintf(stderr, "pthread_create failed\n");
        return -1;
    }
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    // 50 ms: let the server take any pulse still queued
    bench_sleep_ns(50000000);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    char quit = MSG_QUIT;
    if (coid == -1 || MsgSend(coid, &quit, 1, NULL, 0) == -1) {
        perror("quit message");
        return -1;
    }
    pthread_join(ts, NULL);
    ConnectDetach(coid);
    ChannelDestroy(chid);
    if (a->rc == -2 || b->rc == -2) {
        fprintf(stderr, "ConnectAttach failed\n");
        return -1;
    }
    if (timer_failed) {
        fprintf(stderr, "TimerTimeout() failed: %s\n", bench_errname(a->err ? a->err : b->err));
        return -1;
    }

    for (int i = 0; i < slog.n; i++)
        printf("    %7.1f ms  %s\n", ms_since(t0, slog.e[i].t), slog.e[i].what);
    const struct client *cs[2] = { a, b };
    for (int i = 0; i < 2; i++)
        printf("    client %c: sent at %.1f ms, MsgSend() returned at %.1f ms (%.1f ms after "
               "sending): %s\n", cs[i]->name, ms_since(t0, cs[i]->t_send),
               ms_since(t0, cs[i]->t_done), ms_since(cs[i]->t_send, cs[i]->t_done),
               cs[i]->rc == -1 ? bench_errname(cs[i]->err) : "OK (replied)");
    return 0;
}

// Index of the first log line starting with prefix, or -1.
static int find_event(const char *prefix)
{
    for (int i = 0; i < slog.n; i++)
        if (strncmp(slog.e[i].what, prefix, strlen(prefix)) == 0)
            return i;
    return -1;
}

int main(void)
{
    struct client a, b;
    printf("CHECK unblock: TimerTimeout() on a channel with _NTO_CHF_UNBLOCK, for a "
           "SEND-blocked and a REPLY-blocked client\n");
    printf("  server takes %d ms per request; deadlines %d ms; B sends %d ms after A\n",
           SERVER_WORK_NS / 1000000, DEADLINE_NS / 1000000, B_DELAY_NS / 1000000);

    printf("  channel with _NTO_CHF_UNBLOCK (as a resource manager's):\n");
    if (run_case(_NTO_CHF_UNBLOCK, &a, &b) != 0)
        return 1;
    double a_wait = ms_since(a.t_send, a.t_done), b_wait = ms_since(b.t_send, b.t_done);
    int i_reply = find_event("server replied to client A: MsgReply() succeeded");
    int i_pulse = find_event("server received a pulse, code");
    int unblock_ok =
        // A: late but successful
        a.rc == 0 && a_wait >= SERVER_WORK_NS / 1e6 - 1 &&
        b.rc == -1 && b.err == ETIMEDOUT &&
        // B: freed at its deadline
        b_wait < DEADLINE_NS / 1e6 + 20 &&
        // pulse seen after the reply
        i_reply >= 0 && i_pulse > i_reply &&
        // B's message never received
        find_event("server received client B") < 0;
    printf("  => REPLY-blocked client A: %s after %.1f ms; SEND-blocked client B: %s after "
           "%.1f ms; server saw the unblock pulse %s its reply to A\n",
           a.rc == 0 ? "OK" : bench_errname(a.err), a_wait,
           b.rc == 0 ? "OK" : bench_errname(b.err), b_wait,
           i_pulse < 0 ? "never (no pulse)" : (i_pulse > i_reply ? "after" : "before"));

    printf("  channel without _NTO_CHF_UNBLOCK (contrast):\n");
    if (run_case(0, &a, &b) != 0)
        return 1;
    a_wait = ms_since(a.t_send, a.t_done);
    b_wait = ms_since(b.t_send, b.t_done);
    printf("  => REPLY-blocked client A: %s after %.1f ms; SEND-blocked client B: %s after "
           "%.1f ms; server's reply to A: %s\n",
           a.rc == 0 ? "OK" : bench_errname(a.err), a_wait,
           b.rc == 0 ? "OK" : bench_errname(b.err), b_wait,
           find_event("server replied to client A: MsgReply() succeeded") >= 0 ? "succeeded"
                                                                                : "failed");

    check_result(unblock_ok, "see the timeline of the _NTO_CHF_UNBLOCK case above");
    return 0;
}

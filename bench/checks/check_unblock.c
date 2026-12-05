/*
 * bench/checks/check_unblock.c: how TimerTimeout() behaves on a channel made with
 * _NTO_CHF_UNBLOCK, for a client that is SEND-blocked and one that is REPLY-blocked; and does a
 * slow single-threaded server reply before it sees the unblock?
 *
 * Plan ("Camera hang", the exception; "A slow frame is a missed frame"): on an _NTO_CHF_UNBLOCK
 * channel (resource managers such as camd use one),
 *   - a client whose message the server has already received (REPLY-blocked) stays blocked
 *     after its TimerTimeout() fires, until the server replies; a slow server's reply then
 *     arrives late but successful, and the server sees the unblock pulse only after replying;
 *   - a client whose message has not been received yet (SEND-blocked) is freed at its deadline
 *     with ETIMEDOUT.
 * The same is run on a channel without the flag, for contrast: there the REPLY-blocked client
 * should be freed at its deadline too, and the server's late reply should fail.
 *
 * Timeline of each case (times from the start):
 *     0 ms  client A sends, deadline 100 ms. The server receives it at once, then takes
 *           300 ms (it sleeps: a slow server) before replying.
 *    50 ms  client B sends, deadline 100 ms. The server is busy with A, so B waits to be
 *           received (SEND-blocked).
 * The server thread logs when it received each message, when it replied (and whether
 * MsgReply() succeeded), and when it received any pulse.
 *
 * QNX calls (com.qnx.doc.neutrino.lib_ref/topic/...), besides bench.h and checks.h:
 *   ChannelCreate(_NTO_CHF_UNBLOCK)  c/channelcreate.html: "Deliver a pulse when a thread that's
 *                    REPLY-blocked on a channel attempts to unblock before its message is replied
 *                    to ... Setting the _NTO_CHF_UNBLOCK bit in flags prevents a thread that's in
 *                    the REPLY-blocked state from unblocking." The pulse's code is
 *                    _PULSE_CODE_UNBLOCK and its value is the rcvid of the message.
 *   TimerTimeout()   t/timertimeout.html: "MsgSend*() doesn't unblock if the server has already
 *                    received the message via MsgReceive*() and has specified _NTO_CHF_UNBLOCK".
 *   MsgReceive()     m/msgreceive.html: returns 0 for a pulse, which fills a struct _pulse.
 *   MsgReply()       m/msgreply.html: ESRCH if the client "is no longer REPLY-blocked".
 *   ConnectDetach(coid), ChannelDestroy(chid)
 *                          c/connectdetach.html, c/channeldestroy.html: close the connection and
 *                          remove the channel once a case is done.
 *   pthread_create(), pthread_join()  p/pthread_create.html, p/pthread_join.html.
 */
#include "checks.h"

#define SERVER_WORK_NS 300000000   /* the slow server takes 300 ms per request */
#define DEADLINE_NS    100000000   /* each client's TimerTimeout() deadline: 100 ms */
#define B_DELAY_NS      50000000   /* client B sends 50 ms after client A */
#define MSG_QUIT        99

static int64_t t0;
static int chid;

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
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &deadline, NULL);
    c->rc = MsgSend(coid, &c->name, 1, NULL, 0);
    c->err = c->rc == -1 ? errno : 0;
    c->t_done = bench_now_ns();
    ConnectDetach(coid);
    return NULL;
}

/* Run one case; fills a and b. Returns 0, or -1 if a call failed. */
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
    t0 = bench_now_ns() + 20000000;   /* start 20 ms from now, once every thread is ready */
    if (pthread_create(&ts, NULL, server_thread, NULL) != EOK ||
        pthread_create(&ta, NULL, client_thread, a) != EOK ||
        pthread_create(&tb, NULL, client_thread, b) != EOK) {
        fprintf(stderr, "pthread_create failed\n");
        return -1;
    }
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    bench_sleep_ns(50000000);   /* 50 ms: let the server take any pulse still queued */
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

/* Index of the first log line starting with prefix, or -1. */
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
        a.rc == 0 && a_wait >= SERVER_WORK_NS / 1e6 - 1 &&     /* A: late but successful */
        b.rc == -1 && b.err == ETIMEDOUT &&
        b_wait < DEADLINE_NS / 1e6 + 20 &&                     /* B: freed at its deadline */
        i_reply >= 0 && i_pulse > i_reply &&                   /* pulse seen after the reply */
        find_event("server received client B") < 0;            /* B's message never received */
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

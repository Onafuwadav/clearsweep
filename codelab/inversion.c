// Codelab steps 2 and 3: a high client, low server and middle hog on one core; fixed or inherit.

#include "codelab.h"

// requests the client sends, one every BENCH_PERIOD_NS (about 5 s in all)
#define REQUESTS     150
// the server's work per request, in µs
#define WORK_US      200
// the hog: busy HOG_BUSY_MS, then asleep HOG_SLEEP_MS, again
#define HOG_BUSY_MS  20
#define HOG_SLEEP_MS 20
// Inversion: with a fixed-priority server, about half the requests wait for the rest of a burst,
// so the p95 wait sits near a whole burst; above half a burst cannot come from the work alone.
#define INVERSION_P95_MIN_NS ((int64_t)HOG_BUSY_MS * 1000000 / 2)
// Inheritance: the wait is the work plus message passing, well under 1 ms (a burst is far longer).
#define INHERIT_P95_MAX_NS   1000000

struct reply {
    // the priority the server ran at while doing the work
    int32_t prio;
};

static int chid;
static uint64_t work_turns;

// The server: does WORK_US of work for each request and replies with its priority, forever.
static void *server(void *unused)
{
    (void)unused;
    for (;;) {
        char msg;
        rcvid_t rcvid = MsgReceive(chid, &msg, sizeof msg, NULL);
        if (rcvid == -1)
            return NULL;
        if (rcvid == 0)
            // a pulse: nobody waits for a reply
            continue;
        cl_spin(work_turns);
        struct reply rep = { .prio = bench_cur_priority() };
        MsgReply(rcvid, EOK, &rep, sizeof rep);
    }
}

int main(int argc, char **argv)
{
    int fixed = argc == 2 && strcmp(argv[1], "fixed") == 0;
    if (argc != 2 || (!fixed && strcmp(argv[1], "inherit") != 0)) {
        fprintf(stderr, "usage: inversion fixed|inherit\n");
        return 2;
    }
    cl_pin_self(BENCH_PRIO_CLIENT);
    // measured before the hog starts, so nothing slows the trials
    work_turns = cl_turns_for_us(WORK_US);
    printf("step %d: client at %d, server at %d, hog at %d, all on core 0; server channel %s\n",
           fixed ? 2 : 3, BENCH_PRIO_CLIENT, BENCH_PRIO_SERVER, BENCH_PRIO_HOG,
           fixed ? "_NTO_CHF_FIXED_PRIORITY" : "default (priority inheritance on)");

    // _NTO_CHF_FIXED_PRIORITY: the server keeps its own priority while it serves. Without it,
    // the receiving thread runs at its client's priority until it replies.
    chid = ChannelCreate(fixed ? _NTO_CHF_FIXED_PRIORITY : 0);
    if (chid == -1) {
        perror("ChannelCreate");
        return 2;
    }
    static struct cl_hog hog = { .busy_ns = (int64_t)HOG_BUSY_MS * 1000000,
                                 .sleep_ns = (int64_t)HOG_SLEEP_MS * 1000000 };
    pthread_t ts, th;
    if (cl_thread(&ts, BENCH_PRIO_SERVER, server, NULL) != EOK ||
        cl_thread(&th, BENCH_PRIO_HOG, cl_hog_thread, &hog) != EOK) {
        fprintf(stderr, "cannot start the server or hog thread\n");
        return 2;
    }
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        perror("ConnectAttach");
        return 2;
    }

    static int64_t wait_ns[REQUESTS];
    int n_ok = 0, at_own = 0, at_client = 0;
    const int64_t t_start = bench_now_ns() + BENCH_PERIOD_NS;
    for (int i = 0; i < REQUESTS; i++) {
        bench_sleep_until(t_start + (int64_t)i * BENCH_PERIOD_NS);
        char msg = 1;
        struct reply rep = { -1 };
        int64_t t0 = bench_now_ns();
        if (MsgSend(coid, &msg, sizeof msg, &rep, sizeof rep) == -1) {
            perror("client: MsgSend");
            continue;
        }
        wait_ns[n_ok++] = bench_now_ns() - t0;
        at_own += rep.prio == BENCH_PRIO_SERVER;
        at_client += rep.prio == BENCH_PRIO_CLIENT;
    }
    hog.stop = 1;
    pthread_join(th, NULL);
    if (n_ok == 0)
        return cl_verdict(0, "no request was answered");

    int64_t p95 = cl_percentile(wait_ns, n_ok, 95);
    printf("client: %d of %d answered; wait median %.3f ms, p95 %.3f ms, max %.3f ms\n", n_ok,
           REQUESTS, cl_percentile(wait_ns, n_ok, 50) / 1e6, p95 / 1e6, wait_ns[n_ok - 1] / 1e6);
    printf("server: worked at its own %d for %d requests, at the client's %d for %d\n",
           BENCH_PRIO_SERVER, at_own, BENCH_PRIO_CLIENT, at_client);
    if (fixed)
        return cl_verdict(n_ok == REQUESTS && at_own == n_ok && p95 > INVERSION_P95_MIN_NS,
                          "inversion seen: the server stayed at its own priority and the "
                          "high-priority p95 wait is above half the hog's burst");
    return cl_verdict(n_ok == REQUESTS && at_client == n_ok && p95 < INHERIT_P95_MAX_NS,
                      "inheritance: the server ran at the client's priority and the "
                      "high-priority p95 wait is below 1 ms");
}

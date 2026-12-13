// Codelab step 4: a high-priority server, like focusd, serving a low-priority client beside a hog.

#include "codelab.h"

// the server's own priority, like focusd
#define PRIO_HIGH_SERVER 50
// the client's, like httpd
#define PRIO_LOW_CLIENT  15
// requests per case, one every PERIOD_MS
#define REQUESTS  15
#define PERIOD_MS 200
// The server's work per request: WORK_CHUNKS chunks of CHUNK_US µs, about 60 ms, several times
// the hog's sleep even on a fast CPU, so a server at the client's priority meets a burst.
#define WORK_CHUNKS 600
#define CHUNK_US    100
#define HOG_BUSY_MS  20
#define HOG_SLEEP_MS 20
// A burst stops the server for a whole HOG_BUSY_MS; between chunks it is otherwise well under 1 ms.
#define GAP_LIMIT_NS ((int64_t)HOG_BUSY_MS * 1000000 / 2)

struct reply {
    // the priority the server ran at while working
    int32_t prio;
    // the longest time between two of the server's clock reads while working, in ns
    int64_t longest_gap_ns;
};

static int chid;
static uint64_t chunk_turns;

// The server: works in chunks, reading the clock after each; a long gap means it was preempted.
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
        struct reply rep = { .prio = bench_cur_priority(), .longest_gap_ns = 0 };
        int64_t prev = bench_now_ns();
        for (int k = 0; k < WORK_CHUNKS; k++) {
            cl_spin(chunk_turns);
            int64_t now = bench_now_ns();
            if (now - prev > rep.longest_gap_ns)
                rep.longest_gap_ns = now - prev;
            prev = now;
        }
        MsgReply(rcvid, EOK, &rep, sizeof rep);
    }
}

// flags -> one case on a fresh channel; *prio_ok counts requests served at expect_prio, *max_ns
// gets the longest gap of all. Returns the median request's longest gap (ns); -1 if a call failed.
static int64_t run_case(unsigned flags, int expect_prio, int *prio_ok, int64_t *max_ns)
{
    chid = ChannelCreate(flags);
    pthread_t ts;
    if (chid == -1 || cl_thread(&ts, PRIO_HIGH_SERVER, server, NULL) != EOK)
        return -1;
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1)
        return -1;
    static int64_t gap_ns[REQUESTS];
    *prio_ok = 0;
    int64_t t_next = bench_now_ns();
    for (int i = 0; i < REQUESTS; i++) {
        t_next += (int64_t)PERIOD_MS * 1000000;
        bench_sleep_until(t_next);
        char msg = 1;
        struct reply rep = { -1, 0 };
        if (MsgSend(coid, &msg, sizeof msg, &rep, sizeof rep) == -1)
            return -1;
        gap_ns[i] = rep.longest_gap_ns;
        *prio_ok += rep.prio == expect_prio;
    }
    int64_t median = cl_percentile(gap_ns, REQUESTS, 50);
    *max_ns = gap_ns[REQUESTS - 1];
    printf("  channel %-24s: server worked at %d for %d of %d requests; longest time off the "
           "CPU while serving: median %.3f ms, max %.3f ms\n",
           flags ? "_NTO_CHF_FIXED_PRIORITY" : "default (inheritance on)", expect_prio, *prio_ok,
           REQUESTS, median / 1e6, *max_ns / 1e6);
    return median;
}

int main(void)
{
    cl_pin_self(PRIO_HIGH_SERVER);
    chunk_turns = cl_turns_for_us(CHUNK_US);
    printf("step 4: server at %d, client at %d, hog at %d, all on core 0\n", PRIO_HIGH_SERVER,
           PRIO_LOW_CLIENT, BENCH_PRIO_HOG);
    // The client drops to the low priority only after the work is measured.
    if (bench_set_fifo(PRIO_LOW_CLIENT) != 0) {
        perror("sched_setscheduler");
        return 2;
    }
    static struct cl_hog hog = { .busy_ns = (int64_t)HOG_BUSY_MS * 1000000,
                                 .sleep_ns = (int64_t)HOG_SLEEP_MS * 1000000 };
    pthread_t th;
    if (cl_thread(&th, BENCH_PRIO_HOG, cl_hog_thread, &hog) != EOK)
        return 2;

    int fixed_prio_ok, inherit_prio_ok;
    int64_t fixed_max, inherit_max;
    // Fixed: the server keeps its 50, so the hog at 20 cannot preempt it while it serves.
    int64_t fixed_median = run_case(_NTO_CHF_FIXED_PRIORITY, PRIO_HIGH_SERVER, &fixed_prio_ok,
                                    &fixed_max);
    // Default: the server drops to its client's 15 while serving, below the hog.
    int64_t inherit_median = run_case(0, PRIO_LOW_CLIENT, &inherit_prio_ok, &inherit_max);
    hog.stop = 1;
    pthread_join(th, NULL);
    if (fixed_median == -1 || inherit_median == -1) {
        perror("ChannelCreate, ConnectAttach or MsgSend");
        return 2;
    }
    return cl_verdict(fixed_prio_ok == REQUESTS && fixed_max < GAP_LIMIT_NS &&
                      inherit_prio_ok == REQUESTS && inherit_median > GAP_LIMIT_NS,
                      "fixed priority: the server stayed at its own priority and the hog never "
                      "stopped it for half a burst; with inheritance it dropped to the client's "
                      "and the hog stopped it for more");
}

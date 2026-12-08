// Check: does _NTO_CHF_FIXED_PRIORITY stop inheritance for camd's and focusd's cases?

#include "checks.h"

struct server_arg {
    int chid;
    // the server thread's priority just before MsgReceive()
    int prio_before;
    // its priority after MsgReply()
    int prio_after;
};

static void *server_thread(void *p)
{
    struct server_arg *a = p;
    char msg[16];
    a->prio_before = bench_cur_priority();
    rcvid_t rcvid = MsgReceive(a->chid, msg, sizeof msg, NULL);
    if (rcvid <= 0)
        return NULL;
    // while holding the client's message
    int prio = bench_cur_priority();
    MsgReply(rcvid, EOK, &prio, sizeof prio);
    a->prio_after = bench_cur_priority();
    return NULL;
}

// One case. Returns the server's priority while serving, or -1 if a call failed.
static int run_case(int server_prio, int client_prio, int fixed)
{
    struct server_arg a = { .chid = ChannelCreate(fixed ? _NTO_CHF_FIXED_PRIORITY : 0),
                            .prio_before = -1, .prio_after = -1 };
    if (a.chid == -1) {
        perror("ChannelCreate");
        return -1;
    }
    pthread_attr_t attr;
    struct sched_param sp = { .sched_priority = server_prio };
    pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    pthread_attr_setschedparam(&attr, &sp);
    pthread_t tid;
    int rc = pthread_create(&tid, &attr, server_thread, &a);
    pthread_attr_destroy(&attr);
    if (rc != EOK) {
        fprintf(stderr, "pthread_create: %s\n", strerror(rc));
        return -1;
    }
    // 20 ms: let the server reach MsgReceive()
    bench_sleep_ns(20000000);

    if (bench_set_fifo(client_prio) != 0) {
        perror("sched_setscheduler");
        return -1;
    }
    int coid = ConnectAttach(0, 0, a.chid, _NTO_SIDE_CHANNEL, 0);
    int seen = -1;
    char m = 1;
    if (coid == -1 || MsgSend(coid, &m, 1, &seen, sizeof seen) == -1) {
        perror("ConnectAttach/MsgSend");
        return -1;
    }
    pthread_join(tid, NULL);
    ConnectDetach(coid);
    ChannelDestroy(a.chid);
    printf("  server base %2d, client %2d, channel %-24s: server ran at %2d while serving "
           "(%d before receiving, %d after replying)\n", server_prio, client_prio,
           fixed ? "_NTO_CHF_FIXED_PRIORITY" : "default (inheritance on)", seen, a.prio_before,
           a.prio_after);
    return seen;
}

int main(void)
{
    printf("CHECK fixed_priority: _NTO_CHF_FIXED_PRIORITY turns inheritance off on camd's "
           "channel, and keeps focusd at 50 on its own channel\n");
    printf("camd's case (server 10, client 50):\n");
    int camd_on = run_case(10, 50, 0);
    int camd_off = run_case(10, 50, 1);
    printf("focusd's case (server 50, clients 30 and 15):\n");
    int focusd_30_on = run_case(50, 30, 0);
    int focusd_30_off = run_case(50, 30, 1);
    int focusd_15_on = run_case(50, 15, 0);
    int focusd_15_off = run_case(50, 15, 1);
    if (camd_on < 0 || camd_off < 0 || focusd_30_on < 0 || focusd_30_off < 0 ||
        focusd_15_on < 0 || focusd_15_off < 0)
        return 1;

    int ok = camd_on == 50 && camd_off == 10 && focusd_30_on == 30 && focusd_30_off == 50 &&
             focusd_15_on == 15 && focusd_15_off == 50;
    check_result(ok, "see the priorities above; expected 50/10 (camd) and 30/50, 15/50 (focusd)");
    return 0;
}

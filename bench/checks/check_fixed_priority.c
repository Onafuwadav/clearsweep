/*
 * bench/checks/check_fixed_priority.c: does _NTO_CHF_FIXED_PRIORITY turn priority inheritance
 * off, both ways the plan uses it?
 *
 * Plan ("QNX behaviour to confirm"): the flag "turns inheritance off on camd's channel and keeps
 * focusd at 50 on its own".
 *   1. camd's case: a server at 10 serving a client at 50. Without the flag it should work at 50
 *      (inheritance on); with the flag it should stay at 10.
 *   2. focusd's case: a server at 50 serving clients at 30 (scand) and 15 (httpd). Without the
 *      flag it should drop to the client's priority; with the flag it should stay at 50.
 *
 * Each case: a server thread at its priority (SCHED_FIFO) receives one message on a channel made
 * with or without the flag, reads the priority it is running at while holding the message, and
 * replies with it. The client is this program's main thread, set to the client's priority.
 * Server and client are threads of one process: inheritance is applied by the kernel per
 * thread, the same whether the threads share a process or not.
 *
 * QNX calls (com.qnx.doc.neutrino.lib_ref/topic/...), besides bench.h and checks.h:
 *   ChannelCreate(flags)   c/channelcreate.html: "By default, when a message is received from a
 *                          channel, the thread priority of the receiver is set to match that of
 *                          the thread that sent the message." _NTO_CHF_FIXED_PRIORITY: "Receiving
 *                          threads won't change their priorities to those of the sending threads."
 *   ConnectAttach(), MsgSend(), MsgReceive(), MsgReply()  as in bench/client.c and server.c.
 *   ConnectDetach(coid), ChannelDestroy(chid)
 *                          c/connectdetach.html, c/channeldestroy.html: close the connection and
 *                          remove the channel once a case is done.
 *   pthread_attr_setinheritsched(PTHREAD_EXPLICIT_SCHED), pthread_attr_setschedpolicy(),
 *   pthread_attr_setschedparam(), pthread_create(), pthread_join()
 *                          p/pthread_attr_setinheritsched.html, p/pthread_attr_setschedpolicy.html,
 *                          p/pthread_attr_setschedparam.html, p/pthread_create.html,
 *                          p/pthread_join.html: start a thread with its own policy and priority
 *                          (EXPLICIT_SCHED: not copied from the creating thread), and wait for it.
 */
#include "checks.h"

struct server_arg {
    int chid;
    int prio_before;    /* the server thread's priority just before MsgReceive() */
    int prio_after;     /* its priority after MsgReply() */
};

static void *server_thread(void *p)
{
    struct server_arg *a = p;
    char msg[16];
    a->prio_before = bench_cur_priority();
    rcvid_t rcvid = MsgReceive(a->chid, msg, sizeof msg, NULL);
    if (rcvid <= 0)
        return NULL;
    int prio = bench_cur_priority();   /* while holding the client's message */
    MsgReply(rcvid, EOK, &prio, sizeof prio);
    a->prio_after = bench_cur_priority();
    return NULL;
}

/* One case. Returns the server's priority while serving, or -1 if a call failed. */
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
    bench_sleep_ns(20000000);   /* 20 ms: let the server reach MsgReceive() */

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

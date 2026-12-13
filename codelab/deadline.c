// Codelab step 5: TimerTimeout() on MsgSend() to a server that replies and to one that never does.

#include "codelab.h"

#define MSG_QUICK  1
#define MSG_IGNORE 2
// every send's deadline: 100 ms, in ns
#define DEADLINE_NS 100000000
// The timeout fires on the first clock tick past the deadline, plus scheduling in a VM; both are
// far under 20 ms.
#define LATE_LIMIT_NS 20000000

static int chid;

// The server: replies to MSG_QUICK at once and never replies to MSG_IGNORE, like a hung camd.
static void *server(void *unused)
{
    (void)unused;
    for (;;) {
        char msg;
        rcvid_t rcvid = MsgReceive(chid, &msg, sizeof msg, NULL);
        if (rcvid == -1)
            return NULL;
        if (rcvid > 0 && msg == MSG_QUICK)
            MsgReply(rcvid, EOK, NULL, 0);
    }
}

// coid, msg -> MsgSend() with a DEADLINE_NS deadline; *took_ns gets the time it blocked.
// Returns 0 if answered, else the errno: ETIMEDOUT past the deadline; nothing sent if no deadline.
static int send_with_deadline(int coid, char msg, int64_t *took_ns)
{
    const uint64_t deadline_ns = DEADLINE_NS;
    int64_t t0 = bench_now_ns();
    *took_ns = 0;
    // Arms a one-shot timeout for the next kernel call only, so nothing may come between it and
    // MsgSend(). SEND covers waiting to be received, REPLY waiting for the reply.
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &deadline_ns,
                     NULL) == -1)
        // no deadline armed: a send now could block forever, so it is not sent
        return errno;
    long st = MsgSend(coid, &msg, sizeof msg, NULL, 0);
    int err = st == -1 ? errno : 0;
    *took_ns = bench_now_ns() - t0;
    return err;
}

int main(void)
{
    cl_pin_self(BENCH_PRIO_CLIENT);
    printf("step 5: every send has a %.0f ms TimerTimeout() deadline\n", DEADLINE_NS / 1e6);
    chid = ChannelCreate(0);
    pthread_t ts;
    if (chid == -1 || cl_thread(&ts, BENCH_PRIO_SERVER, server, NULL) != EOK) {
        perror("ChannelCreate or the server thread");
        return 2;
    }
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        perror("ConnectAttach");
        return 2;
    }

    int64_t quick_ns, ignored_ns;
    int quick = send_with_deadline(coid, MSG_QUICK, &quick_ns);
    printf("  to a server that replies:      MsgSend() %s after %.3f ms\n",
           quick ? bench_errname(quick) : "answered", quick_ns / 1e6);
    int ignored = send_with_deadline(coid, MSG_IGNORE, &ignored_ns);
    printf("  to a server that never replies: MsgSend() %s after %.3f ms\n",
           ignored ? bench_errname(ignored) : "answered", ignored_ns / 1e6);

    int ok = quick == 0 && quick_ns < DEADLINE_NS && ignored == ETIMEDOUT &&
             ignored_ns >= DEADLINE_NS && ignored_ns < DEADLINE_NS + LATE_LIMIT_NS;
    return cl_verdict(ok, "deadline: the answered send returned before its deadline; the "
                      "unanswered one returned ETIMEDOUT within 20 ms after it");
}

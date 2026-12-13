// Codelab step 1: a client thread sends, a server thread receives and replies, on one channel.

#include "codelab.h"

// requests the client sends
#define REQUESTS 5

struct request {
    uint32_t n;
};
struct reply {
    // n * n, so the client can tell the reply answers its own request
    uint32_t n_squared;
    // the thread the server saw the message come from
    int32_t  sender_tid;
};

static int chid;

// The server: answers every request with n * n, forever.
static void *server(void *unused)
{
    (void)unused;
    for (;;) {
        struct request req;
        struct _msg_info info;
        // Blocks until a client sends; rcvid names that client, which stays blocked until replied.
        rcvid_t rcvid = MsgReceive(chid, &req, sizeof req, &info);
        if (rcvid == -1) {
            perror("server: MsgReceive");
            return NULL;
        }
        if (rcvid == 0)
            // a pulse, not a message: nobody waits for a reply
            continue;
        printf("  server: received %u from thread %d; replying\n", req.n, info.tid);
        struct reply rep = { .n_squared = req.n * req.n, .sender_tid = info.tid };
        // Copies rep into the client's reply buffer and unblocks it; the server does not wait.
        if (MsgReply(rcvid, EOK, &rep, sizeof rep) == -1)
            perror("server: MsgReply");
    }
}

int main(void)
{
    cl_pin_self(BENCH_PRIO_CLIENT);
    printf("step 1: message passing; the client sends %d requests to a server thread\n",
           REQUESTS);

    // A channel is where a server receives; flags 0 keep QNX's defaults.
    chid = ChannelCreate(0);
    if (chid == -1) {
        perror("ChannelCreate");
        return 2;
    }
    pthread_t tid;
    if (cl_thread(&tid, BENCH_PRIO_SERVER, server, NULL) != EOK) {
        fprintf(stderr, "cannot start the server thread\n");
        return 2;
    }
    // A connection to the channel: node 0 is this machine, pid 0 this process. A side channel
    // keeps it apart from file descriptors.
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        perror("ConnectAttach");
        return 2;
    }

    int good = 0;
    for (uint32_t n = 1; n <= REQUESTS; n++) {
        struct request req = { .n = n };
        struct reply rep = { 0, -1 };
        int64_t t0 = bench_now_ns();
        // Sends req, then blocks (SEND-, then REPLY-blocked) until the server replies into rep.
        long st = MsgSend(coid, &req, sizeof req, &rep, sizeof rep);
        int64_t t1 = bench_now_ns();
        if (st == -1) {
            perror("client: MsgSend");
            continue;
        }
        int ok = rep.n_squared == n * n && rep.sender_tid == (int32_t)pthread_self();
        good += ok;
        printf("client (thread %d): sent %u, reply %u, blocked %.3f ms%s\n",
               (int)pthread_self(), n, rep.n_squared, (double)(t1 - t0) / 1e6,
               ok ? "" : " (WRONG reply)");
    }
    ConnectDetach(coid);

    char what[128];
    snprintf(what, sizeof what, "message passing: %d of %d replies answered the client's own "
             "request", good, REQUESTS);
    return cl_verdict(good == REQUESTS, what);
}

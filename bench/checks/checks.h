// Helpers shared by bench/checks: each check prints expected, observed and one RESULT line.

#ifndef CLEARSWEEP_CHECKS_H
#define CLEARSWEEP_CHECKS_H

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/procfs.h>
#include <sys/states.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../bench.h"

// Milliseconds from t0_ns to t_ns, for printouts.
static inline double ms_since(int64_t t0_ns, int64_t t_ns)
{
    return (double)(t_ns - t0_ns) / 1e6;
}

// Status of thread tid of process pid (state, priority, last CPU). Returns EOK or an error.
static inline int thread_status(pid_t pid, pthread_t tid, procfs_status *st)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/ctl", (int)pid);
    int fd = open(path, O_RDONLY);
    if (fd == -1)
        return errno;
    memset(st, 0, sizeof *st);
    st->tid = tid;
    int rc = devctl(fd, DCMD_PROC_TIDSTATUS, st, sizeof *st, NULL);
    close(fd);
    if (rc == EOK && st->tid != tid)
        // the thread is gone; the reply was about the next one
        rc = ESRCH;
    return rc;
}

static inline const char *state_name(int state)
{
    switch (state) {
    case STATE_SEND:    return "SEND-blocked";
    case STATE_REPLY:   return "REPLY-blocked";
    case STATE_RECEIVE: return "RECEIVE-blocked";
    case STATE_RUNNING: return "running";
    case STATE_READY:   return "ready";
    case STATE_NANOSLEEP: return "sleeping";
    case STATE_DEAD:    return "dead";
    default:            return "other";
    }
}

// Print the RESULT line; matches < 0 means "nothing to compare".
static inline void check_result(int matches, const char *how)
{
    if (matches < 0)
        printf("RESULT: observed (the plan leaves this to be checked; nothing to compare)\n");
    else if (matches)
        printf("RESULT: as the plan expects\n");
    else
        printf("RESULT: DIFFERS from the plan: %s\n", how);
    fflush(stdout);
}

// Minimal resource manager for the checks: resmgr_run() registers path, writes 1 byte to ready_fd,
// waits delay_ns (early clients stay SEND-blocked), then serves forever; returns only on error.
typedef int (*check_open_fn)(resmgr_context_t *, io_open_t *, RESMGR_HANDLE_T *, void *);
typedef int (*check_devctl_fn)(resmgr_context_t *, io_devctl_t *, RESMGR_OCB_T *);

static inline int resmgr_run(const char *path, check_open_fn open_fn, check_devctl_fn devctl_fn,
                             int ready_fd, int64_t delay_ns)
{
    static resmgr_connect_funcs_t connect_funcs;
    static resmgr_io_funcs_t io_funcs;
    static iofunc_attr_t attr;
    resmgr_attr_t rattr;

    int chid = ChannelCreate(_NTO_CHF_UNBLOCK | _NTO_CHF_DISCONNECT);
    if (chid == -1) {
        perror("ChannelCreate");
        return -1;
    }
    dispatch_t *dpp = dispatch_create_channel(chid, 0);
    if (!dpp) {
        perror("dispatch_create_channel");
        return -1;
    }
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    if (open_fn)
        connect_funcs.open = open_fn;
    if (devctl_fn)
        io_funcs.devctl = devctl_fn;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
    if (resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &connect_funcs, &io_funcs,
                      &attr) == -1) {
        perror("resmgr_attach");
        return -1;
    }
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) {
        perror("dispatch_context_alloc");
        return -1;
    }
    char one = 1;
    if (write(ready_fd, &one, 1) != 1)
        return -1;
    if (delay_ns > 0)
        bench_sleep_ns(delay_ns);
    for (;;) {
        dispatch_context_t *got = dispatch_block(ctp);
        if (!got) {
            if (errno == EINTR)
                continue;
            perror("dispatch_block");
            return -1;
        }
        ctp = got;
        dispatch_handler(ctp);
    }
}

// -> pid of a child running resmgr_run(), once it says the path is registered; -1 on failure.
static inline pid_t start_resmgr_child(const char *path, check_open_fn open_fn,
                                       check_devctl_fn devctl_fn, int64_t delay_ns)
{
    int p[2];
    if (pipe(p) != 0)
        return -1;
    fflush(stdout);
    pid_t pid = fork();
    if (pid == -1)
        return -1;
    if (pid == 0) {
        close(p[0]);
        resmgr_run(path, open_fn, devctl_fn, p[1], delay_ns);
        _exit(1);
    }
    close(p[1]);
    char c;
    ssize_t n = read(p[0], &c, 1);
    close(p[0]);
    if (n != 1) {
        waitpid(pid, NULL, 0);
        return -1;
    }
    return pid;
}

// Kill a child with SIGKILL and collect it.
static inline void stop_child(pid_t pid)
{
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}

// CLEARSWEEP_CHECKS_H
#endif

/*
 * bench/hello.c: proves the QNX cross-compiler works. Prints this process's ID, its
 * scheduling priority and policy, and the number of CPUs the QNX kernel sees.
 * Exits 0 if every call worked, 1 if not.
 *
 * QNX calls used, each checked in the SDP's C Library Reference
 * (com.qnx.doc.neutrino.lib_ref/topic/...):
 *   getpid()              g/getpid.html: this process's ID.
 *   sched_getparam(0, p)  s/sched_getparam.html: fills p with the scheduling settings of the
 *                         calling thread (on QNX, scheduling belongs to threads, not processes).
 *                         p->sched_priority is the priority it was given; p->sched_curpriority
 *                         is the one it runs at right now, which can be higher for a while
 *                         when it is serving a request from a higher-priority client
 *                         (s/sched_param.html).
 *   sched_getscheduler(0) s/sched_getscheduler.html: the calling thread's scheduling policy:
 *                         FIFO, round robin, or sporadic.
 *   _syspage_ptr          s/_syspage_ptr.html: a pointer to the "system page", a read-only
 *                         block of facts the kernel's startup code fills in at boot. Its
 *                         num_cpu member is the number of CPUs (Building Embedded Systems,
 *                         com.qnx.doc.neutrino.building/topic/syspage/syspage_about.html).
 */
#include <sched.h>
#include <stdio.h>
#include <sys/syspage.h>
#include <unistd.h>

static const char *policy_name(int policy)
{
    switch (policy) {
    case SCHED_FIFO:     return "FIFO";
    case SCHED_RR:       return "round robin";
    case SCHED_SPORADIC: return "sporadic";
    default:             return "other";
    }
}

int main(void)
{
    struct sched_param param;
    int policy;

    printf("hello from QNX\n");
    printf("pid: %d\n", (int)getpid());

    if (sched_getparam(0, &param) != 0) {
        perror("sched_getparam");
        return 1;
    }
    policy = sched_getscheduler(0);
    if (policy == -1) {
        perror("sched_getscheduler");
        return 1;
    }
    printf("priority: %d (running at %d), policy: %s\n", (int)param.sched_priority,
           (int)param.sched_curpriority, policy_name(policy));

    printf("cpus: %u\n", (unsigned)_syspage_ptr->num_cpu);
    return 0;
}

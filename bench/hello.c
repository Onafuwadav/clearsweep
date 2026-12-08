// Proves the QNX cross-compiler works: prints pid, scheduling priority and policy, CPU count.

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

    // On QNX scheduling belongs to threads: pid 0 means the calling thread.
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

    // The system page is the kernel's read-only description of the machine, CPU count included.
    printf("cpus: %u\n", (unsigned)_syspage_ptr->num_cpu);
    return 0;
}

// Check: ThreadCtl() runmask get, pin to core 0, and read back in QNX 8.0.

#include <sys/syspage.h>

#include "checks.h"

// Sample which CPU this thread last ran on, n times; count[c] gets the hits for CPU c.
static int sample_cpus(int n, long count[64])
{
    memset(count, 0, 64 * sizeof count[0]);
    for (int i = 0; i < n; i++) {
        int64_t t_end = bench_now_ns() + 500000;
        while (bench_now_ns() < t_end) {
            // spin 0.5 ms
        }
        bench_sleep_ns(1000000);
        procfs_status st;
        int rc = thread_status(getpid(), pthread_self(), &st);
        if (rc != EOK) {
            fprintf(stderr, "DCMD_PROC_TIDSTATUS: %s\n", strerror(rc));
            return -1;
        }
        if (st.last_cpu < 64)
            count[st.last_cpu]++;
    }
    return 0;
}

static void print_counts(const char *label, const long count[64], unsigned ncpu)
{
    printf("  %s:", label);
    for (unsigned c = 0; c < ncpu && c < 64; c++)
        printf(" CPU %u %ld times;", c, count[c]);
    printf("\n");
}

int main(void)
{
    unsigned ncpu = _syspage_ptr->num_cpu;
    long count[64];
    printf("CHECK runmask: ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET) pins a thread to core 0\n");
    printf("  CPUs: %u\n", ncpu);
    printf("  runmask at start: 0x%x\n", bench_runmask());

    unsigned old;
    if (bench_pin(0x1u, &old) != 0) {
        printf("  pin to 0x1 failed: %s\n", bench_errname(errno));
        check_result(0, "the call failed");
        return 0;
    }
    unsigned now = bench_runmask();
    printf("  pinned to 0x1: call returned the previous mask 0x%x; mask read back 0x%x\n", old,
           now);
    if (sample_cpus(300, count) != 0)
        return 1;
    print_counts("pinned, 300 samples of the CPU it last ran on", count, ncpu);
    long on0 = count[0];

    unsigned all = (ncpu >= 32) ? 0xffffffffu : ((1u << ncpu) - 1u);
    if (bench_pin(all, NULL) != 0) {
        perror("ThreadCtl(all cores)");
        return 1;
    }
    if (sample_cpus(300, count) != 0)
        return 1;
    printf("  all cores allowed (0x%x):\n", bench_runmask());
    print_counts("unpinned, 300 samples", count, ncpu);

    int bad_errno = 0;
    if (ncpu < 32) {
        unsigned bad = 1u << ncpu;
        if (bench_pin(bad, NULL) == 0)
            printf("  mask 0x%x (a core that does not exist) was accepted\n", bad);
        else {
            bad_errno = errno;
            printf("  mask 0x%x (a core that does not exist): %s\n", bad, bench_errname(errno));
        }
    }

    check_result(now == 0x1u && on0 == 300 && bad_errno == EINVAL,
                 "expected mask 0x1 read back, all 300 samples on CPU 0, EINVAL for a bad mask");
    return 0;
}

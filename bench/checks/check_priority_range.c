/*
 * bench/checks/check_priority_range.c: which priorities may a non-root process use?
 *
 * Plan ("The processes"): "the allowed range for non-root processes in 8.0 is to be checked".
 * The plan's priorities are 10 (staged, camd), 15 (httpd), 20 (inspectd), 30 (scand),
 * 50 (focusd) and 60 (superd). The procnto page says unprivileged threads may use 1 to
 * (P - 1), where P is procnto's -P option, 64 by default; higher needs PROCMGR_AID_PRIORITY.
 *
 * Steps: print the SCHED_FIFO range as root; then a child process gives up root (setgid, setuid
 * to 1000, a user ID with no other meaning here) and tries SCHED_FIFO at every priority from 1
 * to 255, printing which ones were allowed and the error for the first refused one.
 *
 * QNX calls (com.qnx.doc.neutrino.lib_ref/topic/...), besides bench.h and checks.h:
 *   sched_get_priority_min(), sched_get_priority_max()
 *                    s/sched_get_priority_min.html, s/sched_get_priority_max.html: the lowest and
 *                    highest priority for a scheduling policy.
 *   setgid(), setuid()  s/setgid.html, s/setuid.html: change the group and user ID. Called by
 *                    root they change them for good, so the child is no longer root.
 *   sched_setscheduler()  s/sched_setscheduler.html: "In order to change its priority to a value
 *                    above the maximum permitted for unprivileged processes, your process must
 *                    have the PROCMGR_AID_PRIORITY ability enabled."
 */
#include "checks.h"

static const struct { int prio; const char *who; } plan_prios[] = {
    { 10, "staged, camd" }, { 15, "httpd" }, { 20, "inspectd" }, { 30, "scand" },
    { 50, "focusd" }, { 60, "superd" },
};

static int child(void)
{
    if (setgid(1000) != 0 || setuid(1000) != 0) {
        perror("setgid/setuid");
        return 1;
    }
    printf("  as user 1000 (not root): getuid() = %d, sched_get_priority_max(SCHED_FIFO) = %d\n",
           (int)getuid(), sched_get_priority_max(SCHED_FIFO));
    static int allowed[256];
    int first_refused = -1, refused_errno = 0;
    for (int p = 1; p <= 255; p++) {
        allowed[p] = bench_set_fifo(p) == 0;
        if (!allowed[p] && first_refused < 0) {
            first_refused = p;
            refused_errno = errno;
        }
    }
    bench_set_fifo(10);   /* back to an ordinary priority before printing */
    /* Print the allowed priorities as ranges. */
    printf("  allowed SCHED_FIFO priorities:");
    for (int p = 1; p <= 255; p++) {
        if (allowed[p] && (p == 1 || !allowed[p - 1])) {
            int q = p;
            while (q < 255 && allowed[q + 1])
                q++;
            printf(" %d-%d", p, q);
        }
    }
    printf("\n");
    if (first_refused > 0)
        printf("  first refused priority: %d (%s)\n", first_refused, bench_errname(refused_errno));
    int all_ok = 1;
    for (size_t i = 0; i < sizeof plan_prios / sizeof plan_prios[0]; i++) {
        int p = plan_prios[i].prio;
        printf("  plan priority %2d (%s): %s for a non-root process\n", p, plan_prios[i].who,
               allowed[p] ? "allowed" : "refused");
        all_ok = all_ok && allowed[p];
    }
    printf("  every plan priority allowed without root: %s\n", all_ok ? "yes" : "no");
    fflush(stdout);
    return 0;
}

int main(void)
{
    printf("CHECK priority_range: the priorities a non-root process may use\n");
    printf("  as root: getuid() = %d, SCHED_FIFO range %d-%d\n", (int)getuid(),
           sched_get_priority_min(SCHED_FIFO), sched_get_priority_max(SCHED_FIFO));
    fflush(stdout);
    pid_t pid = fork();
    if (pid == -1) {
        perror("fork");
        return 1;
    }
    if (pid == 0)
        _exit(child());
    int status;
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return 1;
    check_result(-1, "");
    return 0;
}

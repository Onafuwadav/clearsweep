// Check: which SCHED_FIFO priorities may a non-root process use?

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
    // back to an ordinary priority before printing
    bench_set_fifo(10);
    // Print the allowed priorities as ranges.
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

// check_run_info <run-info.txt>: each fact via lib/stamp's parser; exit 0 if valid, 1 if not.

#include <stdio.h>

#include "../lib/stamp/stamp.h"

int main(int argc, char **argv)
{
    static struct stamp_run_info ri;

    if (argc != 2) {
        fprintf(stderr, "usage: check_run_info <run-info.txt>\n");
        return 2;
    }
    if (stamp_read_run_info(&ri, argv[1]) != STAMP_OK) {
        fprintf(stderr, "check_run_info: %s: %s\n", argv[1], ri.err);
        return 1;
    }
    printf("run-info OK: %s\n", argv[1]);
    printf("  git_commit:   %s\n", ri.git_commit);
    printf("  qemu_version: %s\n", ri.qemu_version);
    printf("  qemu_args:    %s\n", ri.qemu_args);
    printf("  host_cpu:     %s\n", ri.host_cpu);
    printf("  kvm:          %s\n", ri.kvm);
    printf("  vcpus:        %s\n", ri.vcpus);
    printf("  guest_ram_mb: %s\n", ri.guest_ram_mb);
    return 0;
}

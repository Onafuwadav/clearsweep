/*
 * tests/check_run_info.c: check_run_info <run-info.txt>
 * Reads the file with lib/stamp's parser (the one every guest program uses before it writes a
 * stamp) and prints each fact, or the parser's error. Exit 0 if the file is valid, 1 if not.
 * Built and run by "make run-info"; not one of the tests "make test" runs.
 */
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

/*
 * bench/checks/check_shm_survives.c: does a named shared memory object survive the crash of a
 * process that mapped it?
 *
 * Plan ("Frames sit in shared memory, built once by superd"): superd builds the frame store in a
 * named shared memory object; camd maps it read-only, "because camd never writes the store, a
 * camd crash cannot leave it half-filled, and a restarted camd just maps it again". The
 * shm_open page says: "The state of the shared memory object, including all data associated
 * with it, persists until the object is unlinked and all other references are gone."
 *
 * Two cases, each crashing a child with abort() (as csctl's injected crash does):
 *   1. camd's case: this process (as superd) creates /cs-check-shm, fills it with a pattern and
 *      a ready flag; a child (as camd) opens it by name, maps it read-only, reads it, then calls
 *      abort(). Afterwards this process opens it by name again and checks every byte.
 *   2. a harder case: the child itself creates /cs-check-shm2, fills it, and calls abort() while
 *      it is the only process with the object mapped. Afterwards this process opens it by name
 *      and checks every byte.
 * Both objects are removed with shm_unlink() at the end (and before the start, in case an
 * earlier run was stopped half way).
 *
 * QNX calls (com.qnx.doc.neutrino.lib_ref/topic/...), besides bench.h and checks.h:
 *   shm_open(name, flags, mode)  s/shm_open.html: open (or with O_CREAT create) a named shared
 *                                memory object; a name starting with '/' is /dev/shmem/<name>.
 *   ftruncate(fd, size)          f/ftruncate.html: set the object's size.
 *   mmap(NULL, size, prot, MAP_SHARED, fd, 0), munmap()
 *                                m/mmap.html, m/munmap.html: map it into this process's memory;
 *                                PROT_READ alone makes the mapping read-only.
 *   shm_unlink(name)             s/shm_unlink.html: remove the name; the memory goes once no
 *                                process uses it.
 *   abort()                      a/abort.html: end the process with SIGABRT, a crash.
 */
#include <stdlib.h>
#include <sys/mman.h>

#include "checks.h"

#define NAME1 "/cs-check-shm"
#define NAME2 "/cs-check-shm2"
#define SIZE  (1024 * 1024)   /* 1 MB */

static void fill(unsigned char *p)
{
    for (size_t i = 0; i < SIZE; i++)
        p[i] = (unsigned char)(i * 31u + 7u);
}

/* Bytes that differ from the pattern; -1 if the object cannot be opened or mapped. */
static long verify(const char *name, int *open_errno)
{
    *open_errno = 0;
    int fd = shm_open(name, O_RDONLY, 0);
    if (fd == -1) {
        *open_errno = errno;
        return -1;
    }
    unsigned char *p = mmap(NULL, SIZE, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        *open_errno = errno;
        return -1;
    }
    long bad = 0;
    for (size_t i = 0; i < SIZE; i++)
        if (p[i] != (unsigned char)(i * 31u + 7u))
            bad++;
    munmap(p, SIZE);
    return bad;
}

/* Create name with SIZE bytes of the pattern, mapped read/write. Returns the mapping or NULL. */
static unsigned char *create_filled(const char *name)
{
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd == -1 || ftruncate(fd, SIZE) != 0) {
        perror("shm_open/ftruncate");
        return NULL;
    }
    unsigned char *p = mmap(NULL, SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        perror("mmap");
        return NULL;
    }
    fill(p);
    return p;
}

/* Fork a child that runs fn() and then abort()s. Returns 1 if it died of SIGABRT. */
static int crash_child(void (*fn)(void))
{
    fflush(stdout);
    pid_t pid = fork();
    if (pid == -1)
        return 0;
    if (pid == 0) {
        fn();
        abort();
    }
    int status;
    if (waitpid(pid, &status, 0) != pid)
        return 0;
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

static void child_maps_and_reads(void)
{
    int e;
    long bad = verify(NAME1, &e);   /* opens by name, maps read-only, reads every byte */
    printf("  child: mapped %s read-only, %ld bytes differ; now calling abort()\n", NAME1, bad);
    fflush(stdout);
    /* verify() unmapped it; map it again so it is still mapped at the crash */
    int fd = shm_open(NAME1, O_RDONLY, 0);
    if (fd != -1)
        (void)mmap(NULL, SIZE, PROT_READ, MAP_SHARED, fd, 0);
}

static void child_creates(void)
{
    unsigned char *p = create_filled(NAME2);
    printf("  child: created and filled %s (%s); now calling abort() while it is mapped\n",
           NAME2, p ? "ok" : "FAILED");
    fflush(stdout);
}

int main(void)
{
    int e1, e2;
    printf("CHECK shm_survives: a named shared memory object survives the crash of a process "
           "that mapped it\n");
    shm_unlink(NAME1);
    shm_unlink(NAME2);

    unsigned char *p = create_filled(NAME1);
    if (!p)
        return 1;
    printf("  case 1: this process created %s (%d bytes) and filled it\n", NAME1, SIZE);
    int died1 = crash_child(child_maps_and_reads);
    munmap(p, SIZE);   /* this process lets go too: only the name keeps it now */
    long bad1 = verify(NAME1, &e1);
    printf("  case 1: child %s; then, with no process mapping it, %s opened by name: %s\n",
           died1 ? "died of SIGABRT" : "did NOT die of SIGABRT", NAME1,
           bad1 < 0 ? bench_errname(e1) : (bad1 == 0 ? "every byte intact" : "bytes differ"));

    int died2 = crash_child(child_creates);
    long bad2 = verify(NAME2, &e2);
    printf("  case 2: child %s; %s opened by name: %s\n",
           died2 ? "died of SIGABRT" : "did NOT die of SIGABRT", NAME2,
           bad2 < 0 ? bench_errname(e2) : (bad2 == 0 ? "every byte intact" : "bytes differ"));

    shm_unlink(NAME1);
    shm_unlink(NAME2);
    if (!died1 || !died2)
        return 1;
    check_result(bad1 == 0 && bad2 == 0, "an object was gone or changed after the crash");
    return 0;
}

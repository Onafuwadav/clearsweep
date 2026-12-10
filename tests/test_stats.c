// Host tests: lib/stats' ring: header checks, wrap-round, readers that fall behind, torn reads.

#include "test.h"
#include "../lib/stats/stats.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

// A record whose every field follows from its number n, so a torn copy shows as a mismatch.
static void make_entry(struct cs_stats_entry *e, uint64_t n)
{
    memset(e, 0, sizeof *e);
    e->kind = (n % 5 == 0) ? CS_STATS_KIND_SWEEP_END : CS_STATS_KIND_FRAME;
    e->method = CS_METHOD_CLEARSWEEP;
    e->sweep_id = (int64_t)(n / 5);
    e->frame_no = (int64_t)n;
    e->t_frame_ns = (int64_t)n * 3;
    e->z_est_um = (double)n * 0.5;
    e->score = (double)n * 2.0;
    e->peak_z_um = (double)n * 0.25;
    e->t_taken_ns = (int64_t)n * 7;
    e->status = (int32_t)(n % 6);
    e->frames_used = (int32_t)(n % 1000);
    e->frames_missed = (int32_t)(n % 3);
}

static int entry_matches(const struct cs_stats_entry *e, uint64_t n)
{
    struct cs_stats_entry want;
    make_entry(&want, n);
    return memcmp(e, &want, sizeof want) == 0;
}

static struct cs_stats_slot *slot_of(struct cs_stats_header *ring, uint64_t n)
{
    struct cs_stats_slot *s = (struct cs_stats_slot *)(void *)(ring + 1);
    return &s[n & (ring->slot_count - 1)];
}

#define SMALL 8

static void test_header(void)
{
    static unsigned char mem[4096];
    CHECK(stats_ring_bytes(SMALL) == 64 + SMALL * 88);
    CHECK(stats_ring_init(mem, sizeof mem, 6) == STATS_EINVAL);
    CHECK(stats_ring_init(mem, sizeof mem, 0) == STATS_EINVAL);
    CHECK(stats_ring_init(mem, stats_ring_bytes(SMALL) - 1, SMALL) == STATS_EINVAL);
    CHECK(stats_ring_init(NULL, sizeof mem, SMALL) == STATS_EINVAL);
    CHECK(stats_ring_init(mem, sizeof mem, SMALL) == STATS_OK);
    CHECK(stats_ring_check(mem, sizeof mem) == STATS_OK);
    CHECK(stats_ring_check(mem, stats_ring_bytes(SMALL) - 1) == STATS_EINVAL);
    CHECK(stats_ring_check(mem, 10) == STATS_EINVAL);
    struct cs_stats_header *ring = (struct cs_stats_header *)(void *)mem;
    CHECK(stats_ring_count(ring) == 0);
    ring->magic ^= 1;
    CHECK(stats_ring_check(mem, sizeof mem) == STATS_EINVAL);
    ring->magic ^= 1;
    ring->slot_count = 12;
    CHECK(stats_ring_check(mem, sizeof mem) == STATS_EINVAL);
    ring->slot_count = SMALL;
    ring->record_size = 80;
    CHECK(stats_ring_check(mem, sizeof mem) == STATS_EINVAL);
    ring->record_size = sizeof(struct cs_stats_slot);
    ring->version = 2;
    CHECK(stats_ring_check(mem, sizeof mem) == STATS_EINVAL);
}

static void test_in_order_and_wrap(void)
{
    static unsigned char mem[4096];
    CHECK(stats_ring_init(mem, sizeof mem, SMALL) == STATS_OK);
    struct cs_stats_header *ring = (struct cs_stats_header *)(void *)mem;
    struct stats_reader rd;
    struct cs_stats_entry e;
    uint64_t missed = 0;

    // Empty: a reader at the newest waits for record 1.
    stats_reader_newest(&rd, ring);
    CHECK(rd.next == 1);
    CHECK(stats_reader_next(&rd, ring, &e, &missed) == STATS_READ_NONE);

    for (uint64_t n = 1; n <= 3; n++) {
        make_entry(&e, n);
        stats_ring_write(ring, &e);
    }
    CHECK(stats_ring_count(ring) == 3);
    // Written slots hold 2n, done
    CHECK(atomic_load(&slot_of(ring, 2)->seq) == 4);
    for (uint64_t n = 1; n <= 3; n++) {
        CHECK(stats_reader_next(&rd, ring, &e, &missed) == STATS_READ_GOT);
        CHECK(entry_matches(&e, n));
    }
    CHECK(stats_reader_next(&rd, ring, &e, &missed) == STATS_READ_NONE);
    CHECK(missed == 0);

    // A new reader starts at the newest record, not the oldest.
    struct stats_reader late;
    stats_reader_newest(&late, ring);
    CHECK(late.next == 3);
    CHECK(stats_reader_next(&late, ring, &e, &missed) == STATS_READ_GOT);
    CHECK(entry_matches(&e, 3));

    // Wrap-round: 20 records through 8 slots; the newest 8 are all still readable in order.
    for (uint64_t n = 4; n <= 20; n++) {
        make_entry(&e, n);
        stats_ring_write(ring, &e);
    }
    CHECK(stats_ring_count(ring) == 20);
    for (uint64_t n = 13; n <= 20; n++)
        CHECK(atomic_load(&slot_of(ring, n)->seq) == 2 * n);
    struct stats_reader from_start = { 1 };
    missed = 0;
    uint64_t got = 0, want = 13;
    while (stats_reader_next(&from_start, ring, &e, &missed) == STATS_READ_GOT) {
        CHECK(entry_matches(&e, want));
        want++;
        got++;
    }
    CHECK(got == 8);
    CHECK(missed == 12);
}

static void test_reader_falls_behind(void)
{
    static unsigned char mem[4096];
    CHECK(stats_ring_init(mem, sizeof mem, SMALL) == STATS_OK);
    struct cs_stats_header *ring = (struct cs_stats_header *)(void *)mem;
    struct cs_stats_entry e;
    struct stats_reader rd;
    uint64_t missed = 0;
    stats_reader_newest(&rd, ring);
    for (uint64_t n = 1; n <= 4; n++) {
        make_entry(&e, n);
        stats_ring_write(ring, &e);
    }
    CHECK(stats_reader_next(&rd, ring, &e, &missed) == STATS_READ_GOT);
    CHECK(entry_matches(&e, 1));
    // The writer gets 9 records ahead (5..13): records 2..5 are overwritten, 6..13 remain.
    for (uint64_t n = 5; n <= 13; n++) {
        make_entry(&e, n);
        stats_ring_write(ring, &e);
    }
    CHECK(stats_reader_next(&rd, ring, &e, &missed) == STATS_READ_GOT);
    CHECK(entry_matches(&e, 6));
    CHECK(missed == 4);
    CHECK(rd.next == 7);
    // Within a ring's length again: no more lost
    uint64_t want = 7;
    while (stats_reader_next(&rd, ring, &e, &missed) == STATS_READ_GOT)
        CHECK(entry_matches(&e, want++));
    CHECK(want == 14);
    CHECK(missed == 4);
}

static void test_torn(void)
{
    static unsigned char mem[4096];
    CHECK(stats_ring_init(mem, sizeof mem, SMALL) == STATS_OK);
    struct cs_stats_header *ring = (struct cs_stats_header *)(void *)mem;
    struct cs_stats_entry e;
    for (uint64_t n = 1; n <= 5; n++) {
        make_entry(&e, n);
        stats_ring_write(ring, &e);
    }
    // Record 3's slot caught mid-write by record 11 (odd: busy): the reader drops 3, takes 4.
    atomic_store(&slot_of(ring, 3)->seq, 2 * 11 - 1);
    struct stats_reader rd = { 2 };
    uint64_t missed = 0;
    CHECK(stats_reader_next(&rd, ring, &e, &missed) == STATS_READ_GOT);
    CHECK(entry_matches(&e, 2));
    CHECK(stats_reader_next(&rd, ring, &e, &missed) == STATS_READ_GOT);
    CHECK(entry_matches(&e, 4));
    CHECK(missed == 1);
    // A slot already holding a later, whole record (even, but not 2n) is dropped the same way.
    atomic_store(&slot_of(ring, 5)->seq, 2 * 13);
    CHECK(stats_reader_next(&rd, ring, &e, &missed) == STATS_READ_NONE);
    CHECK(missed == 2);
}

// ---- A writer thread racing a reader over a 4-slot ring: every record read must be whole.

#define RACE_SLOTS   4
#define RACE_RECORDS 2000000

static unsigned char race_mem[4096];
static atomic_int race_done;

static void *race_writer(void *arg)
{
    struct cs_stats_header *ring = arg;
    struct cs_stats_entry e;
    for (uint64_t n = 1; n <= RACE_RECORDS; n++) {
        make_entry(&e, n);
        stats_ring_write(ring, &e);
    }
    atomic_store(&race_done, 1);
    return NULL;
}

static void test_race(void)
{
    CHECK(stats_ring_init(race_mem, sizeof race_mem, RACE_SLOTS) == STATS_OK);
    struct cs_stats_header *ring = (struct cs_stats_header *)(void *)race_mem;
    struct stats_reader rd = { 1 };
    pthread_t w;
    CHECK(pthread_create(&w, NULL, race_writer, ring) == 0);
    uint64_t got = 0, missed = 0, bad = 0, last = 0, out_of_order = 0;
    struct cs_stats_entry e;
    for (;;) {
        int finished = atomic_load(&race_done);
        while (stats_reader_next(&rd, ring, &e, &missed) == STATS_READ_GOT) {
            uint64_t n = rd.next - 1;
            if (!entry_matches(&e, n))
                bad++;
            if (n <= last)
                out_of_order++;
            last = n;
            got++;
        }
        if (finished)
            break;
    }
    pthread_join(w, NULL);
    CHECK(bad == 0);
    CHECK(out_of_order == 0);
    // Every record number was either read or counted missed, once.
    CHECK(got + missed == RACE_RECORDS);
    CHECK(got > 0);
    printf("test_stats: race: %llu read whole, %llu missed or torn and dropped, 0 torn kept\n",
           (unsigned long long)got, (unsigned long long)missed);
}

int main(void)
{
    test_header();
    test_in_order_and_wrap();
    test_reader_falls_behind();
    test_torn();
    test_race();
    return TEST_DONE();
}

// The stats ring in memory: focusd writes records, readers copy them without ever blocking it.

#ifndef CLEARSWEEP_STATS_H
#define CLEARSWEEP_STATS_H

#include <stddef.h>
#include <stdint.h>

#include "clearsweep.h"

#define STATS_OK       0
// A bad argument, or memory that is not a ring this code can read
#define STATS_EINVAL (-1)

// Bytes a ring of slot_count slots needs.
size_t stats_ring_bytes(uint32_t slot_count);

// Takes zeroed or reused memory of len bytes and a power-of-two slot_count; writes an empty ring's
// header and clears every slot. STATS_EINVAL if len is too small or slot_count not a power of two.
int stats_ring_init(void *mem, size_t len, uint32_t slot_count);

// Takes memory of len bytes; returns STATS_OK if it holds a ring header this code can read.
int stats_ring_check(const void *mem, size_t len);

// The one writer: takes a ring from stats_ring_init and a record; stores it as the next record
// with no lock and no system call, then makes it visible by bumping write_count.
void stats_ring_write(struct cs_stats_header *ring, const struct cs_stats_entry *e);

// The newest record's number; 0 if none.
uint64_t stats_ring_count(const struct cs_stats_header *ring);

// A reader's place in a ring: the next record number it wants.
struct stats_reader {
    uint64_t next;
};

// Starts a reader at the newest record (or at record 1 if there is none yet).
void stats_reader_newest(struct stats_reader *rd, const struct cs_stats_header *ring);

#define STATS_READ_NONE 0
#define STATS_READ_GOT  1

// Copies the reader's next record into *e and returns STATS_READ_GOT, or STATS_READ_NONE if it is
// not written yet. Records overwritten before they were read are skipped and added to *missed.
int stats_reader_next(struct stats_reader *rd, const struct cs_stats_header *ring,
                      struct cs_stats_entry *e, uint64_t *missed);

#endif

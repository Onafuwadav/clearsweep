// The stats ring: a sequence-checked ring of fixed records in shared memory, one writer.

#include "stats.h"

#include <stdatomic.h>
#include <string.h>

static struct cs_stats_slot *slots_of(struct cs_stats_header *ring)
{
    return (struct cs_stats_slot *)(void *)((char *)ring + sizeof *ring);
}

static const struct cs_stats_slot *cslots_of(const struct cs_stats_header *ring)
{
    return (const struct cs_stats_slot *)(const void *)((const char *)ring + sizeof *ring);
}

size_t stats_ring_bytes(uint32_t slot_count)
{
    return sizeof(struct cs_stats_header) + (size_t)slot_count * sizeof(struct cs_stats_slot);
}

int stats_ring_init(void *mem, size_t len, uint32_t slot_count)
{
    if (!mem || slot_count == 0 || (slot_count & (slot_count - 1)) != 0 ||
        len < stats_ring_bytes(slot_count))
        return STATS_EINVAL;
    struct cs_stats_header *ring = mem;
    ring->magic = CS_STATS_MAGIC;
    ring->version = CS_STATS_VERSION;
    ring->slot_count = slot_count;
    ring->record_size = sizeof(struct cs_stats_slot);
    ring->zero = 0;
    memset(ring->pad, 0, sizeof ring->pad);
    atomic_store_explicit(&ring->write_count, 0, memory_order_release);
    struct cs_stats_slot *s = slots_of(ring);
    for (uint32_t i = 0; i < slot_count; i++) {
        memset(&s[i].e, 0, sizeof s[i].e);
        atomic_store_explicit(&s[i].seq, 0, memory_order_release);
    }
    return STATS_OK;
}

int stats_ring_check(const void *mem, size_t len)
{
    const struct cs_stats_header *ring = mem;
    if (!mem || len < sizeof *ring || ring->magic != CS_STATS_MAGIC ||
        ring->version != CS_STATS_VERSION || ring->record_size != sizeof(struct cs_stats_slot) ||
        ring->slot_count == 0 || (ring->slot_count & (ring->slot_count - 1)) != 0 ||
        len < stats_ring_bytes(ring->slot_count))
        return STATS_EINVAL;
    return STATS_OK;
}

void stats_ring_write(struct cs_stats_header *ring, const struct cs_stats_entry *e)
{
    // Only this writer changes write_count, so a relaxed load of its own last store is exact.
    uint64_t n = atomic_load_explicit(&ring->write_count, memory_order_relaxed) + 1;
    struct cs_stats_slot *s = &slots_of(ring)[n & (ring->slot_count - 1)];
    atomic_store_explicit(&s->seq, 2 * n - 1, memory_order_release);
    // Keeps the record's stores below the busy mark, so a reader that sees them also sees busy.
    atomic_thread_fence(memory_order_release);
    memcpy(&s->e, e, sizeof s->e);
    atomic_store_explicit(&s->seq, 2 * n, memory_order_release);
    atomic_store_explicit(&ring->write_count, n, memory_order_release);
}

uint64_t stats_ring_count(const struct cs_stats_header *ring)
{
    return atomic_load_explicit(&ring->write_count, memory_order_acquire);
}

void stats_reader_newest(struct stats_reader *rd, const struct cs_stats_header *ring)
{
    uint64_t w = stats_ring_count(ring);
    rd->next = w > 0 ? w : 1;
}

int stats_reader_next(struct stats_reader *rd, const struct cs_stats_header *ring,
                      struct cs_stats_entry *e, uint64_t *missed)
{
    uint64_t slots = ring->slot_count;
    for (;;) {
        uint64_t w = stats_ring_count(ring);
        if (rd->next > w)
            return STATS_READ_NONE;
        if (w - rd->next >= slots) {
            // Fell a whole ring behind: those records are gone; jump to the oldest still held.
            *missed += w - slots + 1 - rd->next;
            rd->next = w - slots + 1;
        }
        uint64_t n = rd->next++;
        const struct cs_stats_slot *s = &cslots_of(ring)[n & (slots - 1)];
        uint64_t before = atomic_load_explicit(&s->seq, memory_order_acquire);
        if (before != 2 * n) {
            // Overwritten (or being overwritten) by a later record since write_count was read
            (*missed)++;
            continue;
        }
        memcpy(e, &s->e, sizeof *e);
        // Keeps the copy above the second look at seq.
        atomic_thread_fence(memory_order_acquire);
        uint64_t after = atomic_load_explicit(&s->seq, memory_order_relaxed);
        if (after != before) {
            // The writer reused the slot during the copy: a torn record, dropped
            (*missed)++;
            continue;
        }
        return STATS_READ_GOT;
    }
}

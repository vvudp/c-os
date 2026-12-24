#ifndef COS_HEAP_H
#define COS_HEAP_H

#include <cos/page.h>

struct heap_stats {
    size_t live_objects;
    uint64_t live_bytes;
    size_t slab_pages;
    size_t large_pages;
};

/* Initialize once at boot with a permanent, writable view of each Buddy block. */
bool kheap_init(boot_map_fn map);

/*
 * Single-hart boot or normal context. kmalloc returns max_align_t-aligned
 * storage of unspecified contents, or NULL for zero size or failure.
 * kfree accepts NULL, rejects invalid/interior pointers and unallocated slots.
 * Ownership ends on successful free. A stale pointer can alias a later allocation.
 */
void *kmalloc(size_t size);
bool kfree(void *pointer);
void kheap_read_stats(struct heap_stats *out);

#endif

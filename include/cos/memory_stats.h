#ifndef COS_MEMORY_STATS_H
#define COS_MEMORY_STATS_H

#include <cos/heap.h>
#include <cos/ioremap.h>

struct memory_stats {
    size_t managed_pages;
    size_t free_pages;
    size_t used_pages;
    struct heap_stats heap;
    struct io_stats io;
};

/* One local-IRQ-protected snapshot. Heap pages are already counted in used_pages. */
void memory_read_stats(struct memory_stats *out);

#endif

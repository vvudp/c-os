#include <cos/memory_stats.h>

#include <cos/irq.h>

void memory_read_stats(struct memory_stats *out)
{
    bool enabled = irq_local_save();
    out->managed_pages = page_managed_count();
    out->free_pages = page_free_count();
    out->used_pages = out->managed_pages - out->free_pages;
    kheap_read_stats(&out->heap);
    ioremap_read_stats(&out->io);
    irq_local_restore(enabled);
}

#ifndef COS_PAGE_H
#define COS_PAGE_H

#include <cos/boot_memory.h>

struct page;
typedef void *(*boot_map_fn)(phys_addr_t address, size_t bytes);

#define PAGE_MAX_ORDER 18U

/*
 * Initialize once before enabling interrupts. map must provide a suitably
 * aligned, writable, permanent mapping of the descriptor storage. Success
 * seals boot and transfers all remaining free pages to the page allocator.
 */
bool page_allocator_init(struct boot_allocator *boot, boot_map_fn map);

/*
 * Normal or IRQ context. A spinlock with local IRQs masked protects mutations.
 * Order n allocates 2^n contiguous pages, aligned to the block size.
 * The caller owns the whole block, with unspecified contents, until free.
 * The descriptor is read-only. page_address requires a live allocation.
 * Free requires the block base and original order. Single-page entry points
 * use order zero. Allocation order among blocks is unspecified. An owner
 * must not release an address again after ownership is transferred.
 */
const struct page *page_alloc_order(unsigned int order);
bool page_free_order(phys_addr_t address, unsigned int order);
const struct page *page_alloc(void);
phys_addr_t page_address(const struct page *page);
bool page_free(phys_addr_t address);
size_t page_free_count(void);
size_t page_managed_count(void);

#endif

#ifndef COS_BOOT_MEMORY_H
#define COS_BOOT_MEMORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint64_t phys_addr_t;

#define PAGE_SIZE UINT64_C(4096)
#define BOOT_RAM_MAX 32
#define BOOT_RESERVED_MAX 64
#define BOOT_FREE_MAX (BOOT_RAM_MAX + BOOT_RESERVED_MAX)

struct phys_range {
    phys_addr_t start;
    phys_addr_t end; /* Exclusive. */
};

struct boot_memory {
    struct phys_range ram[BOOT_RAM_MAX];
    struct phys_range reserved[BOOT_RESERVED_MAX];
    size_t ram_count;
    size_t reserved_count;
};

struct boot_allocator {
    struct phys_range free[BOOT_FREE_MAX];
    size_t count;
    bool sealed;
};

/* Begin with zeroed memory. Insertions merge overlapping and adjacent ranges. */
bool boot_memory_add_ram(struct boot_memory *memory, phys_addr_t start, uint64_t size);
bool boot_memory_reserve(struct boot_memory *memory, phys_addr_t start, uint64_t size);

/*
 * Start with a zeroed allocator and a memory map built by the helpers above.
 * Boot CPU only, before the page allocator takes ownership. RAM is rounded in
 * and reservations out. Allocations consume whole pages and alignment padding.
 * Size must be nonzero and alignment a nonzero power of two. Failure leaves
 * the allocator and output unchanged. Allocated memory remains reserved.
 */
bool boot_allocator_init(struct boot_allocator *boot, const struct boot_memory *memory);
bool boot_alloc(struct boot_allocator *boot, size_t size, uint64_t alignment, phys_addr_t *out);

#endif

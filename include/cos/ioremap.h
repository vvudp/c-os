#ifndef COS_IOREMAP_H
#define COS_IOREMAP_H

#include <cos/address_space.h>

struct io_stats {
    size_t mappings;
    size_t mapped_pages;
};

/*
 * Reserve a canonical, unmapped kernel VA window. Keep the address space
 * alive and dedicate the window to this facility. RAM exclusions are copied.
 */
bool ioremap_init(struct address_space *space, const struct boot_memory *memory, virt_addr_t base,
                  size_t pages);

/*
 * Kernel normal context, with the owning address space active. The caller
 * owns and validates a device MMIO resource and uses its I/O accessors.
 * Each view is readable, writable and non-executable. The architecture
 * supplies the device attributes of the underlying physical range.
 * Release with the exact returned pointer after device access has stopped.
 * A stale pointer can alias a later mapping.
 */
volatile void *ioremap(phys_addr_t address, size_t size);
bool iounmap(const volatile void *mapping);
void ioremap_read_stats(struct io_stats *out);

#endif

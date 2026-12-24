#ifndef COS_QEMU_VIRT_MEMORY_H
#define COS_QEMU_VIRT_MEMORY_H

#include <cos/boot_memory.h>
#include <cos/fdt.h>

bool qemu_virt_memory_init(uintptr_t dtb, struct boot_memory *memory, struct boot_allocator *boot,
                          struct fdt_harts *harts);
void *qemu_virt_map_ram(phys_addr_t address, size_t bytes);

#endif

#include "memory.h"

#include <cos/fdt.h>
#include <cos/page.h>

#define VIRT_DRAM_BASE UINT64_C(0x80000000)
#define VIRT_DTB_END_LIMIT UINT64_C(0xc0000000)
#define VIRT_DTB_MAX_BYTES (2U * 1024U * 1024U)

extern char __kernel_start[], __kernel_end[];

static bool in_ram(const struct boot_memory *memory, phys_addr_t start, uint64_t bytes)
{
    for (size_t i = 0; i < memory->ram_count; ++i) {
        struct phys_range ram = memory->ram[i];
        if (start >= ram.start && start < ram.end && bytes <= ram.end - start) {
            return true;
        }
    }
    return false;
}

void *qemu_virt_map_ram(phys_addr_t address, size_t bytes)
{
    /* Admitted Buddy RAM retains its identity mapping when paging is enabled. */
    if (address == 0 || address > UINTPTR_MAX || bytes > UINTPTR_MAX - address) {
        return NULL;
    }
    return (void *)(uintptr_t)address;
}

bool qemu_virt_memory_init(uintptr_t dtb, struct boot_memory *memory, struct boot_allocator *boot,
                          struct fdt_harts *harts)
{
    const phys_addr_t kernel_start = (uintptr_t)__kernel_start;
    const phys_addr_t kernel_end = (uintptr_t)__kernel_end;
    size_t dtb_size;

    /*
     * QEMU/OpenSBI supplies the loaded DTB pointer but no independent length.
     * Trust that firmware populated the object, restrict its parsing window,
     * then confirm the decoded extent is within the board's declared RAM.
     */
    if (dtb < kernel_end || (dtb & 7) != 0 || dtb >= VIRT_DTB_END_LIMIT) {
        return false;
    }

    uint64_t available = VIRT_DTB_END_LIMIT - dtb;
    if (available > VIRT_DTB_MAX_BYTES) {
        available = VIRT_DTB_MAX_BYTES;
    }

    if (!fdt_read_boot((const void *)dtb, (size_t)available, memory, &dtb_size, harts) ||
        !in_ram(memory, VIRT_DRAM_BASE, kernel_end - VIRT_DRAM_BASE) ||
        !in_ram(memory, dtb, dtb_size) ||
        !boot_memory_reserve(memory, VIRT_DRAM_BASE, kernel_start - VIRT_DRAM_BASE) ||
        !boot_memory_reserve(memory, kernel_start, kernel_end - kernel_start) ||
        !boot_memory_reserve(memory, dtb, dtb_size)) {
        return false;
    }

    return boot_allocator_init(boot, memory) && page_allocator_init(boot, qemu_virt_map_ram);
}

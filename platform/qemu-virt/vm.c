#include "vm.h"
#include "virt_devices.h"

#include <cos/page.h>

extern char __kernel_start[], __rodata_start[], __data_start[], __kernel_end[];
extern char __boot_guard[], __trap_guard[];

static struct address_space kernel_space;

static bool alloc_table(phys_addr_t *address)
{
    const struct page *page = page_alloc();
    if (page == NULL) {
        return false;
    }
    *address = page_address(page);
    return true;
}

static void *access_table(phys_addr_t address)
{
    /* Usable RAM keeps its identity mapping when the MMU is enabled. */
    return (void *)(uintptr_t)address;
}

static void release_table(phys_addr_t address)
{
    page_free(address);
}

static bool map_identity(struct address_space *space, phys_addr_t start, phys_addr_t end,
                         unsigned int permissions)
{
    for (phys_addr_t address = start; address < end; address += PAGE_SIZE) {
        if (address > UINTPTR_MAX ||
            !address_space_map(space, (virt_addr_t)address, address, permissions)) {
            return false;
        }
    }
    return true;
}

static bool map_usable_ram(struct address_space *space, const struct boot_memory *memory)
{
    /*
     * Rebuild the usable extents before boot allocations. Buddy metadata and
     * all future page-table pages must stay accessible too.
     */
    struct boot_allocator usable = {0};
    if (!boot_allocator_init(&usable, memory)) {
        return false;
    }
    for (size_t i = 0; i < usable.count; ++i) {
        if (!map_identity(space, usable.free[i].start, usable.free[i].end, VM_READ | VM_WRITE)) {
            return false;
        }
    }
    return true;
}

bool qemu_virt_vm_build(struct address_space *space, const struct boot_memory *memory)
{
    static const struct address_space_table_ops ops = {
        .alloc = alloc_table, .access = access_table, .release = release_table,
    };

    if (!address_space_init(space, &ops)) {
        return false;
    }

    if (!map_identity(space, (uintptr_t)__kernel_start, (uintptr_t)__rodata_start, VM_READ | VM_EXEC) ||
        !map_identity(space, (uintptr_t)__rodata_start, (uintptr_t)__data_start, VM_READ) ||
        !map_identity(space, (uintptr_t)__data_start, (uintptr_t)__boot_guard, VM_READ | VM_WRITE) ||
        !map_identity(space, (uintptr_t)__boot_guard + PAGE_SIZE, (uintptr_t)__trap_guard,
                      VM_READ | VM_WRITE) ||
        !map_identity(space, (uintptr_t)__trap_guard + PAGE_SIZE, (uintptr_t)__kernel_end,
                      VM_READ | VM_WRITE) ||
        !map_usable_ram(space, memory) ||
        !address_space_map(space, VIRT_UART_BASE, VIRT_UART_BASE, VM_READ | VM_WRITE)) {
        address_space_destroy(space);
        return false;
    }
    return true;
}

struct address_space *qemu_virt_vm_init(const struct boot_memory *memory)
{
    if (!qemu_virt_vm_build(&kernel_space, memory)) {
        return NULL;
    }
    if (!address_space_activate(&kernel_space)) {
        address_space_destroy(&kernel_space);
        return NULL;
    }
    return &kernel_space;
}

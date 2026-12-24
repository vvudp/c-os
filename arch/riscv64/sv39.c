#include "sv39_hw.h"

#include <riscv_cpu.h>
#include <stdatomic.h>

#include <cos/arch_mmu.h>
#include <cos/memory.h>

#define SV39_ENTRIES 512U
#define SV39_ROOT_LEVEL 2U
#define SV39_PPN_SHIFT 10U
#define SV39_PAGE_SHIFT 12U
#define SV39_PA_LIMIT (UINT64_C(1) << 56)
#define SV39_VA_HALF (UINT64_C(1) << 38)
#define PTE_VALID (UINT64_C(1) << 0)
#define PTE_ACCESSED (UINT64_C(1) << 6)
#define PTE_DIRTY (UINT64_C(1) << 7)
#define PTE_READ (UINT64_C(1) << 1)
#define PTE_WRITE (UINT64_C(1) << 2)
#define PTE_EXEC (UINT64_C(1) << 3)
#define PTE_USER (UINT64_C(1) << 4)
#define PTE_PERMISSIONS (PTE_READ | PTE_WRITE | PTE_EXEC)
#define PTE_FLAGS_MASK ((UINT64_C(1) << SV39_PPN_SHIFT) - 1)

struct table_ref {
    phys_addr_t pa;
    uint64_t *entries;
};

struct walk_path {
    struct table_ref tables[SV39_ROOT_LEVEL + 1];
    uint64_t *slots[SV39_ROOT_LEVEL + 1];
    unsigned int stop;
};

_Static_assert(SV39_ENTRIES * sizeof(uint64_t) == PAGE_SIZE, "Sv39 table size");

static bool canonical(virt_addr_t va)
{
    return va < SV39_VA_HALF || va >= ~(SV39_VA_HALF - 1);
}

static bool page_aligned(uint64_t address)
{
    return (address & (PAGE_SIZE - 1)) == 0;
}

static bool physical_page(phys_addr_t address)
{
    return page_aligned(address) && address < SV39_PA_LIMIT;
}

static uint64_t table_pte(phys_addr_t address)
{
    return ((address >> SV39_PAGE_SHIFT) << SV39_PPN_SHIFT) | PTE_VALID;
}

static uint64_t leaf_pte(phys_addr_t address, unsigned int permissions)
{
    return table_pte(address) | PTE_ACCESSED |
           ((permissions & VM_USER) ? PTE_USER : 0) |
           ((permissions & VM_READ) ? PTE_READ : 0) |
           ((permissions & VM_WRITE) ? PTE_WRITE | PTE_DIRTY : 0) |
           ((permissions & VM_EXEC) ? PTE_EXEC : 0);
}

static unsigned int leaf_permissions(uint64_t pte)
{
    return ((pte & PTE_READ) ? VM_READ : 0) |
           ((pte & PTE_USER) ? VM_USER : 0) |
           ((pte & PTE_WRITE) ? VM_WRITE : 0) |
           ((pte & PTE_EXEC) ? VM_EXEC : 0);
}

static phys_addr_t pte_address(uint64_t pte)
{
    return (pte >> SV39_PPN_SHIFT) << SV39_PAGE_SHIFT;
}

static bool valid_leaf(uint64_t pte)
{
    return (pte & PTE_VALID) != 0 && (pte & PTE_PERMISSIONS) != 0;
}

static uint64_t *slot(uint64_t *entries, virt_addr_t va, unsigned int level)
{
    unsigned int shift = SV39_PAGE_SHIFT + level * 9;
    return &entries[(va >> shift) & (SV39_ENTRIES - 1)];
}

static bool new_table(const struct address_space_table_ops *ops, struct table_ref *table)
{
    phys_addr_t pa;
    if (!ops->alloc(&pa)) {
        return false;
    }

    uint64_t *entries = physical_page(pa) ? ops->access(pa) : NULL;
    if (entries == NULL || !page_aligned((uintptr_t)entries)) {
        ops->release(pa);
        return false;
    }
    memset(entries, 0, PAGE_SIZE);
    *table = (struct table_ref){pa, entries};
    return true;
}

static bool walk(const struct address_space *space, virt_addr_t va, struct walk_path *path)
{
    phys_addr_t pa = space->root;
    for (unsigned int level = SV39_ROOT_LEVEL;; --level) {
        uint64_t *entries = space->tables->access(pa);
        if (entries == NULL) {
            return false;
        }

        uint64_t *entry = slot(entries, va, level);
        path->tables[level] = (struct table_ref){pa, entries};
        path->slots[level] = entry;
        if (level == 0 || *entry == 0) {
            path->stop = level;
            return true;
        }
        if ((*entry & PTE_FLAGS_MASK) != PTE_VALID) {
            return false;
        }
        pa = pte_address(*entry);
    }
}

static bool sv39_init(struct address_space *space)
{
    struct table_ref root;
    if (!new_table(space->tables, &root)) {
        return false;
    }
    space->root = root.pa;
    return true;
}

static void destroy_table(const struct address_space_table_ops *ops, phys_addr_t pa, unsigned int level)
{
    if (level != 0) {
        uint64_t *entries = ops->access(pa);
        for (size_t i = 0; i < SV39_ENTRIES; ++i) {
            if ((entries[i] & PTE_FLAGS_MASK) == PTE_VALID) {
                destroy_table(ops, pte_address(entries[i]), level - 1);
            }
        }
    }
    ops->release(pa);
}

static void sv39_destroy(struct address_space *space)
{
    destroy_table(space->tables, space->root, SV39_ROOT_LEVEL);
}

static bool sv39_activate(const struct address_space *space)
{
    return riscv_sv39_enable(space->root);
}

/* Allocate a missing branch off-tree. Publish it only after every allocation succeeds. */
static bool map_page(struct address_space *space, virt_addr_t va, uint64_t pte)
{
    struct walk_path path;
    if (!walk(space, va, &path) || *path.slots[path.stop] != 0) {
        return false;
    }

    unsigned int level = path.stop;
    while (level != 0) {
        if (!new_table(space->tables, &path.tables[level - 1])) {
            for (; level < path.stop; ++level) {
                space->tables->release(path.tables[level].pa);
            }
            return false;
        }
        --level;
        path.slots[level] = slot(path.tables[level].entries, va, level);
    }

    *path.slots[0] = pte;
    for (level = 1; level < path.stop; ++level) {
        *path.slots[level] = table_pte(path.tables[level - 1].pa);
    }
    if (path.stop != 0) {
        /* A hardware walk can observe the new branch as soon as it is linked. */
        atomic_thread_fence(memory_order_release);
        *path.slots[path.stop] = table_pte(path.tables[path.stop - 1].pa);
    }
    return true;
}

static bool sv39_map_page(struct address_space *space, virt_addr_t va, phys_addr_t pa,
                          unsigned int permissions)
{
    return canonical(va) && physical_page(pa) && map_page(space, va, leaf_pte(pa, permissions));
}

static bool leaf_path(const struct address_space *space, virt_addr_t va, struct walk_path *path)
{
    return walk(space, va, path) && path->stop == 0 && valid_leaf(*path->slots[0]);
}

static bool table_empty(const uint64_t *entries)
{
    for (size_t i = 0; i < SV39_ENTRIES; ++i) {
        if (entries[i] != 0) {
            return false;
        }
    }
    return true;
}

static bool sv39_unmap_page(struct address_space *space, virt_addr_t va, phys_addr_t *old_pa,
                            void (*sync)(const struct address_space *space))
{
    struct walk_path path;
    if (!canonical(va) || !leaf_path(space, va, &path)) {
        return false;
    }
    phys_addr_t physical = pte_address(*path.slots[0]);
    *path.slots[0] = 0;
    unsigned int removed = 0;
    while (removed < SV39_ROOT_LEVEL && table_empty(path.tables[removed].entries)) {
        ++removed;
        *path.slots[removed] = 0;
    }

    /* A cached walk must no longer reference the detached tables before reuse. */
    sync(space);
    for (unsigned int level = 0; level < removed; ++level) {
        space->tables->release(path.tables[level].pa);
    }
    if (old_pa != NULL) {
        *old_pa = physical;
    }
    return true;
}

static bool sv39_protect_page(struct address_space *space, virt_addr_t va, unsigned int permissions)
{
    struct walk_path path;
    if (!canonical(va) || !leaf_path(space, va, &path)) {
        return false;
    }

    *path.slots[0] = leaf_pte(pte_address(*path.slots[0]), permissions);
    return true;
}

static bool sv39_replace_page(struct address_space *space, virt_addr_t va, phys_addr_t pa,
                              unsigned int permissions)
{
    struct walk_path path;
    if (!canonical(va) || !physical_page(pa) || !leaf_path(space, va, &path)) {
        return false;
    }
    *path.slots[0] = leaf_pte(pa, permissions);
    return true;
}

static bool sv39_lookup(const struct address_space *space, virt_addr_t va, struct vm_mapping *mapping)
{
    struct walk_path path;
    if (!canonical(va) || !leaf_path(space, va, &path)) {
        return false;
    }

    uint64_t pte = *path.slots[0];
    *mapping = (struct vm_mapping){
        pte_address(pte) | (va & (PAGE_SIZE - 1)), leaf_permissions(pte),
    };
    return true;
}

const struct arch_mmu_ops arch_mmu = {
    .init = sv39_init,
    .destroy = sv39_destroy,
    .activate = sv39_activate,
    .flush_local = riscv_sv39_fence,
    .flush_remote = riscv_cpu_flush_remote,
    .map = sv39_map_page,
    .unmap = sv39_unmap_page,
    .protect = sv39_protect_page,
    .replace = sv39_replace_page,
    .lookup = sv39_lookup,
};

#include <cos/address_space.h>

#include <cos/arch_mmu.h>
#include <cos/cpu.h>
#include <cos/spinlock.h>

static struct address_space *current_spaces[COS_MAX_CPUS];
static struct spinlock vm_lock;

static uint64_t active_cpus(const struct address_space *space)
{
    uint64_t mask = 0;
    for (unsigned int cpu = 0; cpu < COS_MAX_CPUS; ++cpu) {
        if (current_spaces[cpu] == space) {
            mask |= UINT64_C(1) << cpu;
        }
    }
    return mask;
}

static bool page_aligned(uint64_t address)
{
    return (address & (PAGE_SIZE - 1)) == 0;
}

static bool valid_permissions(unsigned int permissions)
{
    return (permissions & (VM_READ | VM_WRITE | VM_EXEC)) != 0 &&
           (permissions & ~(VM_READ | VM_WRITE | VM_EXEC | VM_USER)) == 0 &&
           (!(permissions & VM_WRITE) || ((permissions & VM_READ) && !(permissions & VM_EXEC)));
}

static void sync_active(const struct address_space *space)
{
    uint64_t active = active_cpus(space);
    uint64_t local = UINT64_C(1) << cpu_index();
    if ((active & local) != 0) {
        arch_mmu.flush_local();
    }
    if ((active & ~local) != 0) {
        arch_mmu.flush_remote(active & ~local);
    }
}

bool address_space_init(struct address_space *space, const struct address_space_table_ops *tables)
{
    if (tables == NULL || tables->alloc == NULL || tables->access == NULL ||
        tables->release == NULL) {
        return false;
    }

    bool enabled = spin_lock_irqsave(&vm_lock);
    bool success = false;
    if (space->tables == NULL) {
        space->tables = tables;
        success = arch_mmu.init(space);
        if (!success) {
            *space = (struct address_space){0};
        }
    }
    spin_unlock_irqrestore(&vm_lock, enabled);
    return success;
}

bool address_space_destroy(struct address_space *space)
{
    bool enabled = spin_lock_irqsave(&vm_lock);
    bool inactive = space->tables != NULL && active_cpus(space) == 0;
    if (inactive) {
        arch_mmu.destroy(space);
        *space = (struct address_space){0};
    }
    spin_unlock_irqrestore(&vm_lock, enabled);
    return inactive;
}

bool address_space_activate(struct address_space *space)
{
    bool enabled = spin_lock_irqsave(&vm_lock);
    bool success = space->tables != NULL && (space == address_space_current() || arch_mmu.activate(space));
    if (success) {
        current_spaces[cpu_index()] = space;
    }
    spin_unlock_irqrestore(&vm_lock, enabled);
    return success;
}

const struct address_space *address_space_current(void)
{
    return current_spaces[cpu_index()];
}

bool address_space_map(struct address_space *space, virt_addr_t va, phys_addr_t pa,
                       unsigned int permissions)
{
    if (!page_aligned(va) || !page_aligned(pa) || !valid_permissions(permissions)) {
        return false;
    }

    bool enabled = spin_lock_irqsave(&vm_lock);
    bool success = space->tables != NULL && arch_mmu.map(space, va, pa, permissions);
    if (success) {
        sync_active(space);
    }
    spin_unlock_irqrestore(&vm_lock, enabled);
    return success;
}

bool address_space_unmap(struct address_space *space, virt_addr_t va, phys_addr_t *old_pa)
{
    if (!page_aligned(va)) {
        return false;
    }
    bool enabled = spin_lock_irqsave(&vm_lock);
    bool success = space->tables != NULL && arch_mmu.unmap(space, va, old_pa, sync_active);
    spin_unlock_irqrestore(&vm_lock, enabled);
    return success;
}

bool address_space_protect(struct address_space *space, virt_addr_t va, unsigned int permissions)
{
    if (!page_aligned(va) || !valid_permissions(permissions)) {
        return false;
    }

    bool enabled = spin_lock_irqsave(&vm_lock);
    bool success = space->tables != NULL && arch_mmu.protect(space, va, permissions);
    if (success) {
        sync_active(space);
    }
    spin_unlock_irqrestore(&vm_lock, enabled);
    return success;
}

bool address_space_replace(struct address_space *space, virt_addr_t va, phys_addr_t pa,
                           unsigned int permissions)
{
    if (!page_aligned(va) || !page_aligned(pa) || !valid_permissions(permissions)) {
        return false;
    }
    bool enabled = spin_lock_irqsave(&vm_lock);
    bool success = space->tables != NULL && arch_mmu.replace(space, va, pa, permissions);
    if (success) {
        sync_active(space);
    }
    spin_unlock_irqrestore(&vm_lock, enabled);
    return success;
}

bool address_space_lookup(const struct address_space *space, virt_addr_t va, struct vm_mapping *mapping)
{
    if (mapping == NULL) {
        return false;
    }
    bool enabled = spin_lock_irqsave(&vm_lock);
    bool success = space->tables != NULL && arch_mmu.lookup(space, va, mapping);
    spin_unlock_irqrestore(&vm_lock, enabled);
    return success;
}

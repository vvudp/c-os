#include <cos/address_space.h>

#include <cos/arch_mmu.h>
#include <cos/irq.h>

static struct address_space *current_space;

static bool page_aligned(uint64_t address)
{
    return (address & (PAGE_SIZE - 1)) == 0;
}

static bool valid_permissions(unsigned int permissions)
{
    return permissions != 0 && (permissions & ~(VM_READ | VM_WRITE | VM_EXEC)) == 0 &&
           (!(permissions & VM_WRITE) || ((permissions & VM_READ) && !(permissions & VM_EXEC)));
}

static void sync_active(const struct address_space *space)
{
    if (space == current_space) {
        arch_mmu.flush_local();
    }
}

bool address_space_init(struct address_space *space, const struct address_space_table_ops *tables)
{
    if (tables == NULL || tables->alloc == NULL || tables->access == NULL ||
        tables->release == NULL) {
        return false;
    }

    bool enabled = irq_local_save();
    bool success = false;
    if (space->tables == NULL) {
        space->tables = tables;
        success = arch_mmu.init(space);
        if (!success) {
            *space = (struct address_space){0};
        }
    }
    irq_local_restore(enabled);
    return success;
}

bool address_space_destroy(struct address_space *space)
{
    bool enabled = irq_local_save();
    bool inactive = space->tables != NULL && space != current_space;
    if (inactive) {
        arch_mmu.destroy(space);
        *space = (struct address_space){0};
    }
    irq_local_restore(enabled);
    return inactive;
}

bool address_space_activate(struct address_space *space)
{
    bool enabled = irq_local_save();
    bool success = space->tables != NULL && (space == current_space || arch_mmu.activate(space));
    if (success) {
        current_space = space;
    }
    irq_local_restore(enabled);
    return success;
}

const struct address_space *address_space_current(void)
{
    return current_space;
}

bool address_space_map(struct address_space *space, virt_addr_t va, phys_addr_t pa,
                       unsigned int permissions)
{
    if (!page_aligned(va) || !page_aligned(pa) || !valid_permissions(permissions)) {
        return false;
    }

    bool enabled = irq_local_save();
    bool success = space->tables != NULL && arch_mmu.map(space, va, pa, permissions);
    if (success) {
        sync_active(space);
    }
    irq_local_restore(enabled);
    return success;
}

bool address_space_unmap(struct address_space *space, virt_addr_t va, phys_addr_t *old_pa)
{
    if (!page_aligned(va)) {
        return false;
    }
    bool enabled = irq_local_save();
    bool success = space->tables != NULL && arch_mmu.unmap(space, va, old_pa, sync_active);
    irq_local_restore(enabled);
    return success;
}

bool address_space_protect(struct address_space *space, virt_addr_t va, unsigned int permissions)
{
    if (!page_aligned(va) || !valid_permissions(permissions)) {
        return false;
    }

    bool enabled = irq_local_save();
    bool success = space->tables != NULL && arch_mmu.protect(space, va, permissions);
    if (success) {
        sync_active(space);
    }
    irq_local_restore(enabled);
    return success;
}

bool address_space_lookup(const struct address_space *space, virt_addr_t va, struct vm_mapping *mapping)
{
    if (mapping == NULL) {
        return false;
    }
    bool enabled = irq_local_save();
    bool success = space->tables != NULL && arch_mmu.lookup(space, va, mapping);
    irq_local_restore(enabled);
    return success;
}

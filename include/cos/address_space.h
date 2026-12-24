#ifndef COS_ADDRESS_SPACE_H
#define COS_ADDRESS_SPACE_H

#include <cos/boot_memory.h>

typedef uintptr_t virt_addr_t;

enum vm_permission {
    VM_READ = 1U << 0,
    VM_WRITE = 1U << 1,
    VM_EXEC = 1U << 2,
    VM_USER = 1U << 3,
};

struct address_space_table_ops {
    /* Allocate one page and expose a stable, writable, page-aligned view. */
    bool (*alloc)(phys_addr_t *address);
    void *(*access)(phys_addr_t address);
    void (*release)(phys_addr_t address);
};

struct address_space {
    /* Private to the address-space implementation and its architecture backend. */
    const struct address_space_table_ops *tables;
    phys_addr_t root;
};

struct vm_mapping {
    phys_addr_t address;
    unsigned int permissions;
};

/*
 * Zero-initialize before init. A live object is non-copyable and stays at its
 * original address. The space owns its table pages. The caller owns the mapped
 * frames and keeps the table operations alive until destroy. Destruction
 * requires a space inactive on every CPU.
 *
 * Boot or normal context. A space must supply all live kernel
 * mappings before activation. Keep those mappings while it is active.
 * Activating a different space discards all previous local translations.
 * A failed switch leaves the current space unchanged.
 */
bool address_space_init(struct address_space *space, const struct address_space_table_ops *tables);
bool address_space_destroy(struct address_space *space);
bool address_space_activate(struct address_space *space);
const struct address_space *address_space_current(void);

/*
 * Mutations take page bases. Lookup accepts an offset. Write requires read,
 * and W+X is forbidden. The caller synchronizes instruction fetch separately
 * when changing executable contents. Unmap may return the unmapped frame
 * and completes invalidation on all CPUs using the space before the frame
 * may be reused. Table operations run under the VM lock and may not reenter VM.
 */
bool address_space_map(struct address_space *space, virt_addr_t va, phys_addr_t pa,
                       unsigned int permissions);
bool address_space_unmap(struct address_space *space, virt_addr_t va, phys_addr_t *old_pa);
bool address_space_protect(struct address_space *space, virt_addr_t va, unsigned int permissions);
/* Replace an existing leaf without allocating tables, then retire old translations. */
bool address_space_replace(struct address_space *space, virt_addr_t va, phys_addr_t pa,
                           unsigned int permissions);
bool address_space_lookup(const struct address_space *space, virt_addr_t va,
                          struct vm_mapping *mapping);

#endif

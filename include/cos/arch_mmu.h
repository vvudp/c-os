#ifndef COS_ARCH_MMU_H
#define COS_ARCH_MMU_H

#include <cos/address_space.h>

struct arch_mmu_ops {
    /*
     * The common layer holds the VM lock with local IRQs masked. The
     * architecture selects the VA and PA limits and native PTE format.
     */
    bool (*init)(struct address_space *space);
    void (*destroy)(struct address_space *space);
    /* Success retires all local translations. Failure leaves the old root usable. */
    bool (*activate)(const struct address_space *space);
    void (*flush_local)(void);
    /* Complete invalidation synchronously on the specified logical CPUs. */
    void (*flush_remote)(uint64_t cpu_mask);
    bool (*map)(struct address_space *space, virt_addr_t va, phys_addr_t pa,
                unsigned int permissions);
    /*
     * On success, call sync after detaching mappings and before releasing
     * any affected table pages. On failure leave the space unchanged.
     */
    bool (*unmap)(struct address_space *space, virt_addr_t va, phys_addr_t *old_pa,
                  void (*sync)(const struct address_space *space));
    bool (*protect)(struct address_space *space, virt_addr_t va, unsigned int permissions);
    bool (*replace)(struct address_space *space, virt_addr_t va, phys_addr_t pa,
                    unsigned int permissions);
    bool (*lookup)(const struct address_space *space, virt_addr_t va, struct vm_mapping *mapping);
};

/* Supplied by the selected architecture. */
extern const struct arch_mmu_ops arch_mmu;

#endif

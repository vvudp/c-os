#ifndef COS_QEMU_VIRT_VM_H
#define COS_QEMU_VIRT_VM_H

#include <cos/address_space.h>

bool qemu_virt_vm_build(struct address_space *space, const struct boot_memory *memory);
struct address_space *qemu_virt_vm_init(const struct boot_memory *memory);

#endif

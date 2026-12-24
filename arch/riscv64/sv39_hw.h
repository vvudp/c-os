#ifndef COS_RISCV64_SV39_HW_H
#define COS_RISCV64_SV39_HW_H

#include <cos/boot_memory.h>

bool riscv_sv39_enable(phys_addr_t root);
void riscv_sv39_fence(void);

#endif

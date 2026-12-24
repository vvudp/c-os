#ifndef COS_RISCV64_CPU_H
#define COS_RISCV64_CPU_H

#include <cos/cpu.h>
#include <stdbool.h>

void riscv_cpu_prepare(unsigned int index, uintptr_t hart_id, void *stack_end);
void riscv_cpu_enter(unsigned int index);
uintptr_t riscv_cpu_trap_top(void);
void riscv_cpu_online(void);
void riscv_cpu_flush_remote(uint64_t mask);

#endif

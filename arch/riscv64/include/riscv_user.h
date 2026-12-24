#ifndef COS_RISCV64_USER_H
#define COS_RISCV64_USER_H

#include <cos/arch_user.h>
#include <trap.h>

bool riscv_user_enter_kernel(void);
uintptr_t riscv_user_syscall(struct riscv_trap_frame *frame);
uintptr_t riscv_user_fault(struct riscv_trap_frame *frame);
uintptr_t riscv_user_interrupt(struct riscv_trap_frame *frame, bool preempt);

#endif

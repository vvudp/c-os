#ifndef COS_RISCV64_USER_H
#define COS_RISCV64_USER_H

#include <cos/arch_user.h>
#include <trap.h>

bool riscv_user_enter_kernel(void);
/* With local IRQs masked, resume the interrupted user or unwind to its kernel thread. */
void riscv_user_resume(void);
uintptr_t riscv_user_unwind(const struct riscv_trap_frame *frame);

#endif

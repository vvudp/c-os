#ifndef COS_RISCV64_TRAP_H
#define COS_RISCV64_TRAP_H

#include "trap_offsets.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct riscv_trap_frame {
    _Alignas(16) uint64_t x[32];
    uint64_t sepc;
    uint64_t sstatus;
    uint64_t scause;
    uint64_t stval;
};

_Static_assert(_Alignof(struct riscv_trap_frame) == 16, "trap frame alignment");
_Static_assert(offsetof(struct riscv_trap_frame, x) == RV_TF_X(0), "register array offset");
_Static_assert(sizeof(uint64_t) == RV_TF_X(1), "register stride");
_Static_assert(offsetof(struct riscv_trap_frame, x[31]) == RV_TF_X(31), "last register offset");
_Static_assert(offsetof(struct riscv_trap_frame, sepc) == RV_TF_SEPC, "sepc offset");
_Static_assert(offsetof(struct riscv_trap_frame, sstatus) == RV_TF_SSTATUS, "sstatus offset");
_Static_assert(offsetof(struct riscv_trap_frame, scause) == RV_TF_SCAUSE, "scause offset");
_Static_assert(offsetof(struct riscv_trap_frame, stval) == RV_TF_STVAL, "stval offset");
_Static_assert(sizeof(struct riscv_trap_frame) == RV_TF_SIZE, "trap frame size");

#define RV_SCAUSE_INTERRUPT (UINT64_C(1) << 63)
#define RV_SSTATUS_UXL64 (UINT64_C(2) << 32)

enum {
    RV_EXCEPTION_ILLEGAL = 2,
    RV_EXCEPTION_BREAKPOINT = 3,
    RV_ECALL_USER = 8,
    RV_ECALL_SUPERVISOR = 9,
    RV_EXCEPTION_INSTRUCTION_PAGE_FAULT = 12,
    RV_EXCEPTION_LOAD_PAGE_FAULT = 13,
    RV_EXCEPTION_STORE_PAGE_FAULT = 15,
    RV_IRQ_SUPERVISOR_TIMER = 5,
    RV_IRQ_SUPERVISOR_SOFTWARE = 1,
};

enum riscv_trap_kind {
    RISCV_TRAP_EXCEPTION,
    RISCV_TRAP_ECALL,
    RISCV_TRAP_INTERRUPT,
};

static inline enum riscv_trap_kind riscv_trap_kind(uint64_t cause)
{
    if (cause & RV_SCAUSE_INTERRUPT) {
        return RISCV_TRAP_INTERRUPT;
    }
    if (cause == RV_ECALL_USER || cause == RV_ECALL_SUPERVISOR) {
        return RISCV_TRAP_ECALL;
    }
    return RISCV_TRAP_EXCEPTION;
}

typedef bool (*riscv_exception_handler_t)(const struct riscv_trap_frame *frame,
                                         uint64_t *resume_pc);

/*
 * The handler borrows frame for the duration of the call. It may select a
 * resume address, or return false to halt. Runs on the local trap stack with
 * local IRQs disabled. No sleeping, nested traps, or registry changes.
 * Register and unregister from normal context with local IRQs disabled.
 */
void riscv_trap_init(void);
void riscv_ipi_enable(void);
bool riscv_exception_register(unsigned int cause, riscv_exception_handler_t handler);
bool riscv_exception_unregister(unsigned int cause);
/* Zero resumes the frame, an aligned frame requests kernel rescheduling, and
 * a tagged kernel stack unwinds execution of a user process. */
uintptr_t riscv_trap_dispatch(struct riscv_trap_frame *frame);

#endif

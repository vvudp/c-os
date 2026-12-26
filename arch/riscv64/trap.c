#include "trap.h"
#include <riscv_cpu.h>
#include <riscv_user.h>

#include <cos/early_console.h>
#include <cos/irq.h>
#include <cos/sched.h>

#define EXCEPTION_COUNT 16U

extern void riscv_trap_entry(void);

static riscv_exception_handler_t exception_handlers[COS_MAX_CPUS][EXCEPTION_COUNT];

void riscv_trap_init(void)
{
    __asm__ volatile ("sd gp, 8(%0)\n\tcsrw sscratch, %0\n\tcsrw stvec, %1"
                      :: "r"(riscv_cpu_trap_top()), "r"(riscv_trap_entry) : "memory");
}

void riscv_ipi_enable(void)
{
    __asm__ volatile ("csrsi sie, %0" :: "i"(RV_SIE_SSIE) : "memory");
}

bool irq_local_save(void)
{
    uintptr_t status;
    __asm__ volatile ("csrrci %0, sstatus, %1" : "=r"(status) : "i"(RV_SSTATUS_SIE) : "memory");
    return (status & RV_SSTATUS_SIE) != 0;
}

void irq_local_restore(bool enabled)
{
    if (enabled) {
        __asm__ volatile ("csrsi sstatus, %0" :: "i"(RV_SSTATUS_SIE) : "memory");
    } else {
        __asm__ volatile ("csrci sstatus, %0" :: "i"(RV_SSTATUS_SIE) : "memory");
    }
}

bool riscv_exception_register(unsigned int cause, riscv_exception_handler_t handler)
{
    if (cause >= EXCEPTION_COUNT || riscv_trap_kind(cause) != RISCV_TRAP_EXCEPTION ||
        handler == NULL || exception_handlers[cpu_index()][cause] != NULL) {
        return false;
    }

    exception_handlers[cpu_index()][cause] = handler;
    return true;
}

bool riscv_exception_unregister(unsigned int cause)
{
    if (cause >= EXCEPTION_COUNT || exception_handlers[cpu_index()][cause] == NULL) {
        return false;
    }

    exception_handlers[cpu_index()][cause] = NULL;
    return true;
}

static _Noreturn void trap_fatal(const char *reason, const struct riscv_trap_frame *frame)
{
    early_console_write(reason);
    early_console_write_hex("C-OS: scause = ", frame->scause);
    early_console_write_hex("C-OS: sepc = ", frame->sepc);
    early_console_write_hex("C-OS: stval = ", frame->stval);
    for (;;) {
        __asm__ volatile ("wfi");
    }
}

uintptr_t riscv_trap_dispatch(struct riscv_trap_frame *frame)
{
    uint64_t cause = frame->scause & ~RV_SCAUSE_INTERRUPT;
    bool user = (frame->sstatus & RV_SSTATUS_SPP) == 0;
    if (user && !riscv_user_enter_kernel()) {
        trap_fatal("BOOT:FAIL unexpected user trap\n", frame);
    }

    switch (riscv_trap_kind(frame->scause)) {
    case RISCV_TRAP_ECALL:
        if (user && cause == RV_ECALL_USER) {
            return riscv_user_unwind(frame);
        }
        trap_fatal("BOOT:FAIL unsupported system call\n", frame);
    case RISCV_TRAP_INTERRUPT:
        if (cause == RV_IRQ_SUPERVISOR_SOFTWARE) {
            __asm__ volatile ("csrci sip, %0" :: "i"(RV_SIE_SSIE) : "memory");
            sched_request_preempt();
        } else if (cause != RV_IRQ_SUPERVISOR_TIMER || !irq_dispatch(IRQ_LOCAL_TIMER)) {
            trap_fatal("BOOT:FAIL unhandled interrupt\n", frame);
        }
        if (sched_take_preempt_request()) {
            if (user) {
                return riscv_user_unwind(frame);
            }
            struct riscv_trap_frame *saved = (void *)(uintptr_t)(frame->x[2] - sizeof(*frame));
            *saved = *frame;
            return (uintptr_t)saved;
        }
        if (user) {
            riscv_user_resume();
        }
        return 0;
    case RISCV_TRAP_EXCEPTION:
        if (user) {
            return riscv_user_unwind(frame);
        }
        if (cause < EXCEPTION_COUNT && exception_handlers[cpu_index()][cause] != NULL) {
            uint64_t resume_pc = frame->sepc;
            if (exception_handlers[cpu_index()][cause](frame, &resume_pc) && (resume_pc & 1) == 0) {
                frame->sepc = resume_pc;
                return 0;
            }
        }
        trap_fatal("BOOT:FAIL unhandled exception\n", frame);
    }
}

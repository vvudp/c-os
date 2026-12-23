#include "trap.h"

#include <cos/early_console.h>
#include <cos/irq.h>

#define EXCEPTION_COUNT 16U

extern char __trap_stack_top[];
extern void riscv_trap_entry(void);

static riscv_exception_handler_t exception_handlers[EXCEPTION_COUNT];

void riscv_trap_init(void)
{
    __asm__ volatile ("csrw sscratch, %0\n\tcsrw stvec, %1"
                      :: "r"(__trap_stack_top), "r"(riscv_trap_entry) : "memory");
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
        handler == NULL || exception_handlers[cause] != NULL) {
        return false;
    }

    exception_handlers[cause] = handler;
    return true;
}

bool riscv_exception_unregister(unsigned int cause)
{
    if (cause >= EXCEPTION_COUNT || exception_handlers[cause] == NULL) {
        return false;
    }

    exception_handlers[cause] = NULL;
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

void riscv_trap_dispatch(struct riscv_trap_frame *frame)
{
    uint64_t cause = frame->scause & ~RV_SCAUSE_INTERRUPT;

    switch (riscv_trap_kind(frame->scause)) {
    case RISCV_TRAP_ECALL:
        trap_fatal("BOOT:FAIL unsupported system call\n", frame);
    case RISCV_TRAP_INTERRUPT:
        if (cause == RV_IRQ_SUPERVISOR_TIMER && irq_dispatch(IRQ_LOCAL_TIMER)) {
            return;
        }
        trap_fatal("BOOT:FAIL unhandled interrupt\n", frame);
    case RISCV_TRAP_EXCEPTION:
        if ((frame->sstatus & RV_SSTATUS_SPP) != 0 && cause < EXCEPTION_COUNT &&
            exception_handlers[cause] != NULL) {
            uint64_t resume_pc = frame->sepc;
            if (exception_handlers[cause](frame, &resume_pc) && (resume_pc & 1) == 0) {
                frame->sepc = resume_pc;
                return;
            }
        }
        trap_fatal("BOOT:FAIL unhandled exception\n", frame);
    }
}

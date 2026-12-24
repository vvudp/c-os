#include <cos/early_console.h>
#include <cos/irq.h>
#include <cos/timer.h>
#include <stdatomic.h>
#include <trap.h>
#include <riscv_cpu.h>

extern void riscv_test_breakpoint(void);
extern void riscv_test_illegal(void);
extern unsigned int riscv_test_timer_resume(uint64_t deadline,
                                            const _Atomic unsigned int *count,
                                            unsigned int expected);
extern char riscv_test_breakpoint_pc[], riscv_test_breakpoint_next[];
extern char riscv_test_breakpoint_done[];
extern char riscv_test_illegal_pc[], riscv_test_illegal_next[];

uint64_t riscv_test_saved_sp;
static unsigned int breakpoint_count;
static bool illegal_seen;

static bool valid_frame(const struct riscv_trap_frame *frame, uint64_t cause)
{
    return (uintptr_t)frame == riscv_cpu_trap_top() - RV_TF_SIZE &&
           ((uintptr_t)frame & 15) == 0 && (frame->x[2] & 15) == 0 &&
           frame->scause == cause && frame->x[0] == 0 &&
           (frame->sstatus & (RV_SSTATUS_SIE | RV_SSTATUS_SPIE | RV_SSTATUS_SPP)) ==
               RV_SSTATUS_SPP;
}

static bool expect_illegal(const struct riscv_trap_frame *frame, uint64_t *resume_pc)
{
    if (illegal_seen || !valid_frame(frame, RV_EXCEPTION_ILLEGAL) ||
        frame->sepc != (uintptr_t)riscv_test_illegal_pc) {
        return false;
    }

    illegal_seen = true;
    *resume_pc = (uintptr_t)riscv_test_illegal_next;
    return true;
}

static bool expect_breakpoint(const struct riscv_trap_frame *frame, uint64_t *resume_pc)
{
    if (!valid_frame(frame, RV_EXCEPTION_BREAKPOINT) || frame->x[2] != riscv_test_saved_sp) {
        return false;
    }

    for (size_t reg = 1; reg < 32; ++reg) {
        if (reg != 2 && frame->x[reg] != 0x100 + reg) {
            return false;
        }
    }

    if (breakpoint_count == 0 && frame->sepc == (uintptr_t)riscv_test_breakpoint_pc) {
        *resume_pc = (uintptr_t)riscv_test_breakpoint_next;
    } else if (breakpoint_count == 1 && frame->sepc == (uintptr_t)riscv_test_breakpoint_next) {
        *resume_pc = (uintptr_t)riscv_test_breakpoint_done;
    } else {
        return false;
    }

    ++breakpoint_count;
    return true;
}

static bool test_exceptions(void)
{
    if (riscv_trap_kind(RV_ECALL_USER) != RISCV_TRAP_ECALL ||
        riscv_trap_kind(RV_ECALL_SUPERVISOR) != RISCV_TRAP_ECALL ||
        riscv_trap_kind(RV_SCAUSE_INTERRUPT | RV_ECALL_USER) != RISCV_TRAP_INTERRUPT ||
        riscv_exception_register(RV_ECALL_USER, expect_illegal) ||
        !riscv_exception_register(RV_EXCEPTION_ILLEGAL, expect_illegal)) {
        return false;
    }

    riscv_test_illegal();
    if (!illegal_seen || irq_local_save() || !riscv_exception_unregister(RV_EXCEPTION_ILLEGAL) ||
        !early_console_write("TRAP:ILLEGAL\n")) {
        return false;
    }

    if (!riscv_exception_register(RV_EXCEPTION_BREAKPOINT, expect_breakpoint) ||
        riscv_exception_register(RV_EXCEPTION_BREAKPOINT, expect_breakpoint)) {
        return false;
    }
    riscv_test_breakpoint();
    return breakpoint_count == 2 && !irq_local_save() &&
           riscv_exception_unregister(RV_EXCEPTION_BREAKPOINT) &&
           early_console_write("TRAP:BREAKPOINT\n");
}

static void count_irq(void *context)
{
    unsigned int *count = context;
    ++*count;
}

static bool test_irq_registry(void)
{
    const unsigned int line = IRQ_LINE_COUNT - 1;
    unsigned int count = 0;

    return !irq_dispatch(line) && !irq_dispatch(IRQ_LINE_COUNT) &&
           !irq_register(IRQ_LINE_COUNT, count_irq, &count) &&
           !irq_register(line, NULL, &count) &&
           irq_register(line, count_irq, &count) && !irq_register(line, count_irq, &count) &&
           irq_dispatch(line) && count == 1 &&
           irq_unregister(line) && !irq_dispatch(line) && !irq_unregister(line);
}

struct timer_probe {
    uint64_t seen_at;
    _Atomic unsigned int count;
    bool masked;
};

static void record_tick(void *context)
{
    struct timer_probe *probe = context;
    probe->masked = !irq_local_save();
    if (timer_read(&probe->seen_at)) {
        ++probe->count;
    }
}

static bool test_timer(void)
{
    struct timer_probe probe = {0};
    uint64_t start;
    if (!timer_read(&start) || !timer_arm(start + 50000, record_tick, &probe) ||
        !timer_cancel() || timer_cancel()) {
        return false;
    }

    for (unsigned int expected = 1; expected <= 2; ++expected) {
        uint64_t now;
        if (!timer_read(&now) || now < start) {
            return false;
        }

        uint64_t deadline = now + 50000;
        if (!timer_arm(deadline, record_tick, &probe) ||
            timer_arm(deadline, record_tick, &probe) ||
            riscv_test_timer_resume(deadline, &probe.count, expected) != (RV_SSTATUS_SIE | 1) ||
            probe.count != expected || !probe.masked || probe.seen_at < deadline ||
            timer_cancel()) {
            return false;
        }
        start = probe.seen_at;
    }

    return early_console_write("TRAP:TIMER\n");
}

bool riscv_run_trap_tests(void)
{
    return test_irq_registry() && test_exceptions() && test_timer();
}

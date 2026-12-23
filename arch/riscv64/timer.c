#include "riscv_timer.h"

#include "sbi.h"
#include "trap_offsets.h"

#include <cos/timer.h>

static uint64_t read_ticks(void)
{
    uint64_t ticks;
    __asm__ volatile ("rdtime %0" : "=r"(ticks) :: "memory");
    return ticks;
}

static void set_irq_enabled(bool enabled)
{
    if (enabled) {
        __asm__ volatile ("csrs sie, %0" :: "r"((uintptr_t)RV_SIE_STIE) : "memory");
    } else {
        __asm__ volatile ("csrc sie, %0" :: "r"((uintptr_t)RV_SIE_STIE) : "memory");
    }
}

static const struct timer_ops sbi_timer_ops = {
    .read_ticks = read_ticks,
    .set_deadline = riscv_sbi_timer_set,
    .set_irq_enabled = set_irq_enabled,
};

bool riscv_timer_init(void)
{
    return riscv_sbi_timer_available() && timer_bind(&sbi_timer_ops);
}

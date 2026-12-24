#include <riscv_cpu.h>

#include <cos/memory.h>
#include <sbi.h>
#include <stddef.h>
#include <stdatomic.h>

struct riscv_cpu {
    uintptr_t trap_top;
    uintptr_t hart_id;
    unsigned int index;
};

_Static_assert(offsetof(struct riscv_cpu, trap_top) == 0, "trap entry uses offset zero");

static struct riscv_cpu cpus[COS_MAX_CPUS];
static _Atomic uint64_t online;

static const struct riscv_cpu *local_cpu(void)
{
    const struct riscv_cpu *cpu;
    __asm__ volatile ("mv %0, tp" : "=r"(cpu) :: "memory");
    return cpu;
}

void riscv_cpu_prepare(unsigned int index, uintptr_t hart_id, void *stack_end)
{
    struct riscv_cpu *cpu = &cpus[index];
    uintptr_t anchor = (uintptr_t)stack_end - 16;
    uintptr_t pointer = (uintptr_t)cpu;
    *cpu = (struct riscv_cpu){anchor, hart_id, index};
    memcpy((void *)anchor, &pointer, sizeof(pointer));
}

void riscv_cpu_enter(unsigned int index)
{
    __asm__ volatile ("mv tp, %0" :: "r"(&cpus[index]) : "memory");
}

uintptr_t riscv_cpu_trap_top(void)
{
    return local_cpu()->trap_top;
}

unsigned int cpu_index(void)
{
    return local_cpu()->index;
}

void riscv_cpu_online(void)
{
    atomic_fetch_or_explicit(&online, UINT64_C(1) << cpu_index(), memory_order_release);
}

uint64_t cpu_online_mask(void)
{
    return atomic_load_explicit(&online, memory_order_acquire);
}

void cpu_reschedule(unsigned int index)
{
    if (!riscv_sbi_send_ipi(cpus[index].hart_id)) {
        __builtin_trap();
    }
}

void cpu_wait_interrupt(void)
{
    __asm__ volatile ("wfi" ::: "memory");
}

void riscv_cpu_flush_remote(uint64_t mask)
{
    for (unsigned int index = 0; index < COS_MAX_CPUS; ++index) {
        if ((mask & (UINT64_C(1) << index)) != 0 &&
            !riscv_sbi_remote_sfence(cpus[index].hart_id)) {
            /* Returning could allow reuse while the remote translation is live. */
            __builtin_trap();
        }
    }
}

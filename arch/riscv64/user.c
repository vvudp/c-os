#include <riscv_user.h>

#include <cos/cpu.h>

struct user_run {
    struct riscv_trap_frame *frame;
    uintptr_t kernel_stack;
    struct address_space *kernel_space;
    struct address_space *user_space;
};

/* Only the local CPU accesses its slot. Clear it before IRQs or scheduling resume. */
static struct user_run *runs[COS_MAX_CPUS];

extern void riscv_user_enter(struct riscv_trap_frame *frame, uintptr_t *kernel_stack);

enum user_event arch_user_enter(struct user_context *context, struct address_space *space,
                                const struct address_space *kernel)
{
    unsigned int cpu = cpu_index();
    struct user_run run = {
        .frame = &context->frame,
        .kernel_space = (struct address_space *)kernel,
        .user_space = space,
    };
    if (runs[cpu] != NULL || !address_space_activate(space)) {
        return USER_ENTRY_FAILED;
    }

    /* Never restore privileged status from a saved or cloned context. */
    run.frame->sstatus = RV_SSTATUS_UXL64 | RV_SSTATUS_SPIE;
    runs[cpu] = &run;
    __asm__ volatile ("fence.i" ::: "memory");
    riscv_user_enter(run.frame, &run.kernel_stack);
    runs[cpu] = NULL;

    switch (run.frame->scause) {
    case RV_ECALL_USER:
        run.frame->sepc += 4; /* Only ecall consumes the trapping instruction. */
        return USER_SYSCALL;
    case RV_EXCEPTION_STORE_PAGE_FAULT:
        return USER_STORE_PAGE_FAULT;
    case RV_EXCEPTION_ILLEGAL:
        return USER_ILLEGAL_INSTRUCTION;
    default:
        return (run.frame->scause & RV_SCAUSE_INTERRUPT) ? USER_PREEMPTED : USER_FAULT;
    }
}

bool riscv_user_enter_kernel(void)
{
    const struct user_run *run = runs[cpu_index()];
    return run != NULL && address_space_current() == run->user_space &&
           address_space_activate(run->kernel_space);
}

void riscv_user_resume(void)
{
    if (!address_space_activate(runs[cpu_index()]->user_space)) {
        __builtin_trap();
    }
}

uintptr_t riscv_user_unwind(const struct riscv_trap_frame *frame)
{
    const struct user_run *run = runs[cpu_index()];
    struct riscv_trap_frame *saved = run->frame;
    /* Save native words before releasing the trap stack. x0 is constant and
     * sstatus is built from scratch on every entry. */
    for (size_t i = 1; i < sizeof(frame->x) / sizeof(frame->x[0]); ++i) {
        saved->x[i] = frame->x[i];
    }
    saved->sepc = frame->sepc;
    saved->scause = frame->scause;
    saved->stval = frame->stval;
    /* A low tag distinguishes returning to a saved kernel continuation. */
    return run->kernel_stack | RV_TRAP_KERNEL_RETURN;
}

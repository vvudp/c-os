#include <riscv_user.h>

#include <cos/cpu.h>
#include <cos/irq.h>
#include <cos/memory.h>
#include <cos/sched.h>

enum user_boundary {
    USER_SYSCALL,
    USER_PREEMPTED,
    USER_FAULTED,
};

struct user_run {
    struct riscv_trap_frame frame;
    uintptr_t kernel_stack;
    struct address_space *kernel_space;
    struct address_space *user_space;
    enum user_boundary boundary;
};

static struct user_run *runs[COS_MAX_CPUS];

extern void riscv_user_enter(struct riscv_trap_frame *frame, uintptr_t *kernel_stack);

bool arch_user_run(struct user_thread *user)
{
    const struct thread *thread = thread_current();
    const struct address_space *kernel = address_space_current();
    if (thread == NULL || kernel == NULL || thread->task->address_space != kernel) {
        return false;
    }

    struct user_run run = {.kernel_space = (struct address_space *)kernel};
    struct user_context *context = process_context(user);
    for (;;) {
        bool enabled = irq_local_save();
        if (!process_prepare_user(user)) {
            irq_local_restore(enabled);
            return true;
        }
        unsigned int cpu = cpu_index();
        run.user_space = process_space(user);
        if (runs[cpu] != NULL || !address_space_activate(run.user_space)) {
            irq_local_restore(enabled);
            return false;
        }
        run.frame.sepc = context->pc;
        run.frame.sstatus = RV_SSTATUS_UXL64 | RV_SSTATUS_SPIE;
        memcpy(run.frame.x, context->x, sizeof(context->x));
        runs[cpu] = &run;
        __asm__ volatile ("fence.i" ::: "memory");
        riscv_user_enter(&run.frame, &run.kernel_stack);
        runs[cpu] = NULL;

        context->pc = run.frame.sepc;
        memcpy(context->x, run.frame.x, sizeof(context->x));
        if (run.boundary == USER_FAULTED) {
            bool retry = process_fault(user, run.frame.scause, run.frame.stval,
                                       run.frame.scause == RV_EXCEPTION_STORE_PAGE_FAULT);
            irq_local_restore(enabled);
            if (!retry) {
                return true;
            }
        } else if (run.boundary == USER_SYSCALL) {
            irq_local_restore(true);
            enum syscall_action action = process_syscall(user);
            irq_local_restore(enabled);
            if (action == SYSCALL_EXIT) {
                return true;
            }
            if (action == SYSCALL_YIELD) {
                thread_yield();
            }
        } else {
            irq_local_restore(enabled);
            thread_yield();
        }
    }
}

bool riscv_user_enter_kernel(void)
{
    const struct user_run *run = runs[cpu_index()];
    return run != NULL && address_space_current() == run->user_space &&
           address_space_activate(run->kernel_space);
}

static uintptr_t unwind_user(struct riscv_trap_frame *frame, enum user_boundary boundary)
{
    struct user_run *run = runs[cpu_index()];
    run->boundary = boundary;
    run->frame = *frame;
    /* A low tag distinguishes returning to a saved kernel continuation. */
    return run->kernel_stack | RV_TRAP_KERNEL_RETURN;
}

uintptr_t riscv_user_syscall(struct riscv_trap_frame *frame)
{
    frame->sepc += 4;
    return unwind_user(frame, USER_SYSCALL);
}

uintptr_t riscv_user_fault(struct riscv_trap_frame *frame)
{
    return unwind_user(frame, USER_FAULTED);
}

uintptr_t riscv_user_interrupt(struct riscv_trap_frame *frame, bool preempt)
{
    if (preempt) {
        return unwind_user(frame, USER_PREEMPTED);
    }
    if (!address_space_activate(runs[cpu_index()]->user_space)) {
        __builtin_trap();
    }
    return 0;
}

#ifndef COS_RISCV64_USER_CONTEXT_H
#define COS_RISCV64_USER_CONTEXT_H

#include <trap.h>

/* Owned by one user thread. The assembly restore path consumes this frame directly. */
struct user_context {
    struct riscv_trap_frame frame;
};

enum {
    RV_USER_RA = 1,
    RV_USER_SP = 2,
    RV_USER_TP = 4,
    RV_USER_A0 = 10,
    RV_USER_A7 = 17,
};

/* Both start helpers receive a zeroed context. Signal delivery preserves the live one. */
static inline void arch_user_start(struct user_context *context, uint64_t entry, uint64_t sp)
{
    context->frame.sepc = entry;
    context->frame.x[RV_USER_SP] = sp;
}

static inline void arch_user_start_thread(struct user_context *context, uint64_t entry,
                                          uint64_t arg, uint64_t sp, uint64_t restorer,
                                          uint64_t tls)
{
    arch_user_start(context, entry, sp);
    context->frame.x[RV_USER_RA] = restorer;
    context->frame.x[RV_USER_A0] = arg;
    context->frame.x[RV_USER_TP] = tls;
}

static inline void arch_user_signal(struct user_context *context, uint64_t handler,
                                    uint64_t restorer, unsigned int signal)
{
    context->frame.sepc = handler;
    context->frame.x[RV_USER_RA] = restorer;
    context->frame.x[RV_USER_A0] = signal;
}

static inline uint64_t arch_user_syscall_number(const struct user_context *context)
{
    return context->frame.x[RV_USER_A7];
}

/* Borrow a0-a5 until the handler writes the result or replaces the context. */
static inline const uint64_t *arch_user_syscall_args(const struct user_context *context)
{
    return &context->frame.x[RV_USER_A0];
}

static inline void arch_user_set_result(struct user_context *context, int64_t value)
{
    context->frame.x[RV_USER_A0] = (uint64_t)value;
}

static inline uint64_t arch_user_fault_address(const struct user_context *context)
{
    return context->frame.stval;
}

static inline uint64_t arch_user_fault_cause(const struct user_context *context)
{
    return context->frame.scause;
}

#endif

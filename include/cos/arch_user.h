#ifndef COS_ARCH_USER_H
#define COS_ARCH_USER_H

#include <arch/user_context.h>
#include <cos/address_space.h>

enum user_event {
    USER_ENTRY_FAILED,
    USER_SYSCALL,
    USER_PREEMPTED,
    USER_STORE_PAGE_FAULT,
    USER_ILLEGAL_INSTRUCTION,
    USER_FAULT,
};

/*
 * Enter once on the calling thread's home CPU with local IRQs masked.
 * Borrow the thread's exclusive context and both live roots until return.
 * Always return on the original kernel root with local IRQs masked. Only
 * fault events have a diagnostic cause and a store page fault may retry.
 */
enum user_event arch_user_enter(struct user_context *context, struct address_space *space,
                                const struct address_space *kernel);

#endif

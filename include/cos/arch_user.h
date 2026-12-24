#ifndef COS_ARCH_USER_H
#define COS_ARCH_USER_H

#include <cos/process.h>

struct user_thread;

struct user_context {
    uint64_t x[32];
    uint64_t pc;
};

/* Runs on the user thread's fixed home CPU and returns to the kernel root. */
bool arch_user_run(struct user_thread *thread);

/* The architecture owns neither the process nor the context it borrows. */
struct user_context *process_context(struct user_thread *thread);
struct address_space *process_space(struct user_thread *thread);
bool process_prepare_user(struct user_thread *thread);
enum syscall_action process_syscall(struct user_thread *thread);
bool process_fault(struct user_thread *thread, uint64_t cause, uint64_t address, bool store);

#endif

#ifndef COS_SCHED_H
#define COS_SCHED_H

#include <cos/address_space.h>
#include <cos/page.h>

enum thread_state {
    THREAD_READY,
    THREAD_RUNNING,
    THREAD_IDLE,
    THREAD_EXITED,
};

typedef void (*thread_entry_t)(void *argument);

struct thread;

struct task {
    const struct address_space *address_space;
    struct thread *threads;
    size_t thread_count;
};

struct thread {
    struct task *task;
    struct thread *task_next;
    struct thread *ready_next;
    enum thread_state state;
    void *context;
    void *stack;
    phys_addr_t stack_pa;
    thread_entry_t entry;
    void *argument;
};

struct runqueue {
    struct thread *head;
    struct thread *tail;
};

struct cpu {
    uintptr_t hart_id;
    struct thread *current;
    struct thread *idle;
    struct thread *exited;
    struct runqueue runqueue;
};

/* The bootstrap thread borrows its stack and the active kernel space. */
bool sched_init(uintptr_t hart_id, const struct address_space *space, boot_map_fn map_stack);

/*
 * Single-hart boot or thread context in the kernel task's address space.
 * The structures are scheduler-owned. Call without holding any lock that
 * must survive a switch. The scheduler owns new threads and their stacks.
 * The caller keeps argument valid for the thread's lifetime. New threads
 * start with local IRQs enabled. A resumed thread retains its prior IRQ state.
 * The bootstrap/idle thread remains alive for the life of the scheduler.
 */
bool thread_create(thread_entry_t entry, void *argument);
const struct thread *thread_current(void);
void thread_yield(void);
_Noreturn void thread_exit(void);

#endif

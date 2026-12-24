#ifndef COS_SCHED_H
#define COS_SCHED_H

#include <cos/address_space.h>
#include <cos/page.h>

enum thread_state {
    THREAD_READY,
    THREAD_RUNNING,
    THREAD_IDLE,
    THREAD_EXITED,
    THREAD_BLOCKED,
};

typedef void (*thread_entry_t)(void *argument);
typedef bool (*wait_condition_t)(void *context);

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
    struct thread *wait_next;
    enum thread_state state;
    void *context;
    void *stack;
    phys_addr_t stack_pa;
    thread_entry_t entry;
    void *argument;
    unsigned int cpu_index;
};

struct runqueue {
    struct thread *head;
    struct thread *tail;
};

struct wait_queue {
    struct thread *head;
    struct thread *tail;
};

struct cpu {
    uintptr_t hart_id;
    struct thread *current;
    struct thread *idle;
    struct thread *exited;
    struct runqueue runqueue;
    struct wait_queue tick_waiters;
    uint64_t ticks;
    bool preempt_requested;
};

/* The bootstrap thread borrows its stack and the active kernel space. */
bool sched_init(uintptr_t hart_id, const struct address_space *space, boot_map_fn map_stack);
bool sched_attach_cpu(uintptr_t hart_id);
void sched_request_preempt(void);
bool sched_local_ready(void);

/* Start preemption once at boot with local IRQs disabled. Units are timer ticks. */
bool sched_start_preemption(uint64_t interval);

/* Trap dispatch consumes this request with local IRQs disabled. If true, call
 * thread_yield after leaving the CPU's trap stack, still with local IRQs masked.
 */
bool sched_take_preempt_request(void);

/*
 * Boot or thread context in the kernel task's address space.
 * The structures are scheduler-owned. Call without holding any lock that
 * must survive a switch. The scheduler owns new threads and their stacks.
 * The caller keeps argument valid for the thread's lifetime. New threads
 * start with local IRQs enabled. A resumed thread retains its prior IRQ state.
 * The bootstrap/idle thread remains alive for the life of the scheduler.
 */
/* Rotate new threads among online CPUs, or select an explicit online CPU. */
bool thread_create(thread_entry_t entry, void *argument);
bool thread_create_on(unsigned int cpu, thread_entry_t entry, void *argument);
/* Voluntary migration from normal kernel thread context without CPU-local
 * resources held. The call returns on the destination with the prior IRQ state. */
bool thread_migrate(unsigned int cpu);
const struct thread *thread_current(void);
void thread_yield(void);
/* Sleep until a local scheduler tick. The idle thread cannot block. */
bool thread_wait_tick(void);
_Noreturn void thread_exit(void);

/*
 * Zero-initialize the caller-owned queue before use and keep it alive until
 * all waiters and publishers are finished. The scheduler owns its links.
 * Wait from ordinary non-idle kernel thread context. The condition runs with
 * the scheduler lock held and local IRQs masked. It must not reenter the
 * scheduler, block, switch threads, or enable IRQs. The
 * caller owns context for the duration of the wait. On success the condition
 * was true under the IRQ mask. Invalid arguments, the idle thread, and a
 * different active address space are rejected.
 * For cross-CPU conditions, publish and check under sched_lock, using the
 * locked wait/wake variants below when check and consumption must be atomic.
 * An IRQ-masked section alone protects only CPU-local conditions.
 */
bool wait_queue_wait(struct wait_queue *queue, wait_condition_t ready, void *context);

/*
 * Wake one FIFO waiter, returning false for a null or empty queue. A wake makes the
 * waiter runnable. Thread and IRQ contexts may call this. Both APIs preserve
 * the caller's local IRQ state.
 */
bool wait_queue_wake_one(struct wait_queue *queue);

/* IRQs must be masked. The caller must arrange thread lifetime to use the
 * returned pointer, as a remote waiter can run immediately after unlock.
 */
const struct thread *wait_queue_wake_first(struct wait_queue *queue);

/* Shared scheduler/condition lock. Only locked scheduler calls may switch
 * while it is held. IRQ state belongs to the calling thread across a switch. */
bool sched_lock(void);
void sched_unlock(bool enabled);
bool wait_queue_wait_locked(struct wait_queue *queue, wait_condition_t ready, void *context);
const struct thread *wait_queue_wake_first_locked(struct wait_queue *queue);
_Noreturn void thread_exit_locked(void);

#endif

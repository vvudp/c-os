#ifndef COS_SYNC_H
#define COS_SYNC_H

#include <cos/sched.h>

struct mutex {
    const struct thread *owner;
    struct wait_queue waiters;
};

struct completion {
    size_t pending;
    struct wait_queue waiters;
};

/*
 * Zero-initialize these caller-owned objects and keep them at the same address
 * until all operations finish. The scheduler lock protects internal state
 * across CPUs with local IRQs masked.
 * All operations preserve the caller's IRQ state.
 *
 * Mutex operations run in kernel thread context. The idle thread may acquire
 * only an unlocked mutex. Locks are non-recursive and must be released by the
 * owner before it exits. A contended unlock hands off to the first waiter.
 */
bool mutex_lock(struct mutex *mutex);
bool mutex_try_lock(struct mutex *mutex);
bool mutex_unlock(struct mutex *mutex);

/*
 * Each successful signal publishes one credit and wakes at most one waiter.
 * Signal is IRQ-safe and fails at SIZE_MAX without changing the count. The
 * wait consumes one credit and may block in a non-idle kernel thread. Try-wait
 * consumes a stored credit without blocking and is also IRQ-safe.
 */
bool completion_signal(struct completion *completion);
bool completion_wait(struct completion *completion);
bool completion_try_wait(struct completion *completion);

#endif

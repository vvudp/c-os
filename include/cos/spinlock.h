#ifndef COS_SPINLOCK_H
#define COS_SPINLOCK_H

#include <cos/irq.h>
#include <stdatomic.h>

/* Zero-initialize before publication. Non-recursive, acquire/release ordering.
 * Use the IRQ-saving form for locks reachable in an interrupt on the same CPU.
 * Ordinary spinlocks must not be held across a thread switch. */
struct spinlock {
    atomic_uint held;
};

static inline void spin_lock(struct spinlock *lock)
{
    while (atomic_exchange_explicit(&lock->held, 1, memory_order_acquire)) {
        while (atomic_load_explicit(&lock->held, memory_order_relaxed)) {
        }
    }
}

static inline void spin_unlock(struct spinlock *lock)
{
    atomic_store_explicit(&lock->held, 0, memory_order_release);
}

static inline bool spin_lock_irqsave(struct spinlock *lock)
{
    bool enabled = irq_local_save();
    spin_lock(lock);
    return enabled;
}

static inline void spin_unlock_irqrestore(struct spinlock *lock, bool enabled)
{
    spin_unlock(lock);
    irq_local_restore(enabled);
}

#endif

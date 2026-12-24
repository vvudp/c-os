#include <cos/sync.h>

static bool mutex_handed_off(void *context)
{
    const struct mutex *mutex = context;
    return mutex->owner == thread_current();
}

bool mutex_lock(struct mutex *mutex)
{
    const struct thread *self = thread_current();
    if (mutex == NULL || self == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    bool acquired = false;
    if (mutex->owner == NULL) {
        mutex->owner = self;
        acquired = true;
    } else if (mutex->owner != self) {
        acquired = wait_queue_wait_locked(&mutex->waiters, mutex_handed_off, mutex);
    }
    sched_unlock(enabled);
    return acquired;
}

bool mutex_try_lock(struct mutex *mutex)
{
    const struct thread *self = thread_current();
    if (mutex == NULL || self == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    bool acquired = mutex->owner == NULL;
    if (acquired) {
        mutex->owner = self;
    }
    sched_unlock(enabled);
    return acquired;
}

bool mutex_unlock(struct mutex *mutex)
{
    const struct thread *self = thread_current();
    if (mutex == NULL || self == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    bool owned = mutex->owner == self;
    if (owned) {
        mutex->owner = wait_queue_wake_first_locked(&mutex->waiters);
    }
    sched_unlock(enabled);
    return owned;
}

static bool completion_pending(void *context)
{
    const struct completion *completion = context;
    return completion->pending != 0;
}

bool completion_signal(struct completion *completion)
{
    if (completion == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    bool signaled = completion->pending < SIZE_MAX;
    if (signaled) {
        ++completion->pending;
        wait_queue_wake_first_locked(&completion->waiters);
    }
    sched_unlock(enabled);
    return signaled;
}

bool completion_wait(struct completion *completion)
{
    if (completion == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    bool acquired = completion_pending(completion) ||
                    wait_queue_wait_locked(&completion->waiters, completion_pending, completion);
    if (acquired) {
        --completion->pending;
    }
    sched_unlock(enabled);
    return acquired;
}

bool completion_try_wait(struct completion *completion)
{
    if (completion == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    bool acquired = completion_pending(completion);
    if (acquired) {
        --completion->pending;
    }
    sched_unlock(enabled);
    return acquired;
}

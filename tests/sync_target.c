#include <cos/sync.h>

#include <cos/irq.h>
#include <cos/timer.h>
#include <stdatomic.h>

struct mutex_test {
    struct mutex lock;
    unsigned int order[2];
    size_t acquired;
    bool valid;
};

struct lock_waiter {
    struct mutex_test *test;
    unsigned int id;
};

static void take_mutex(void *argument)
{
    struct lock_waiter *waiter = argument;
    struct mutex_test *test = waiter->test;
    bool enabled = irq_local_save();
    bool not_owner = !mutex_unlock(&test->lock);
    bool acquired = mutex_lock(&test->lock);
    bool masked = !irq_local_save();
    if (acquired && test->acquired < sizeof(test->order) / sizeof(test->order[0])) {
        test->order[test->acquired++] = waiter->id;
    }
    bool released = acquired && mutex_unlock(&test->lock);
    test->valid = test->valid && enabled && not_owner && masked && released;
    irq_local_restore(enabled);
}

static bool test_mutex(void)
{
    struct mutex_test test = {.valid = true};
    struct lock_waiter first = {&test, 1};
    struct lock_waiter second = {&test, 2};
    if (!mutex_try_lock(&test.lock)) {
        return false;
    }
    bool nonrecursive = !mutex_try_lock(&test.lock) && !mutex_lock(&test.lock);
    bool created = thread_create(take_mutex, &first) && thread_create(take_mutex, &second);
    thread_yield();
    bool blocked = test.acquired == 0;
    bool released = mutex_unlock(&test.lock);
    bool no_barging = !mutex_try_lock(&test.lock);
    if (!no_barging) {
        mutex_unlock(&test.lock);
    }
    thread_yield();
    return created && nonrecursive && blocked && released && no_barging && test.valid &&
           test.acquired == 2 && test.order[0] == 1 && test.order[1] == 2 &&
           !mutex_unlock(&test.lock);
}

struct completion_test {
    struct completion event;
    bool signaled;
    bool restored_irq;
    atomic_bool finished;
};

static void signal_from_irq(void *argument)
{
    struct completion_test *test = argument;
    bool masked = !irq_local_save();
    bool signaled = completion_signal(&test->event);
    test->signaled = masked && signaled && !irq_local_save();
}

static void wait_for_completion(void *argument)
{
    struct completion_test *test = argument;
    bool consumed = completion_wait(&test->event);
    bool enabled = irq_local_save();
    test->restored_irq = consumed && enabled;
    test->finished = true;
    irq_local_restore(enabled);
}

static bool test_completion(void)
{
    struct completion_test test = {0};
    struct completion full = {.pending = SIZE_MAX};
    if (completion_signal(&full) || full.pending != SIZE_MAX ||
        completion_wait(&test.event) || !completion_signal(&test.event) ||
        !completion_signal(&test.event) || !completion_wait(&test.event) ||
        !completion_try_wait(&test.event) || completion_try_wait(&test.event) ||
        !thread_create(wait_for_completion, &test)) {
        return false;
    }

    thread_yield();
    bool blocked = !test.finished;
    uint64_t now;
    if (!timer_read(&now) || !timer_arm(now, signal_from_irq, &test)) {
        completion_signal(&test.event);
        thread_yield();
        return false;
    }
    irq_local_restore(true);
    while (!test.finished) {
    }
    bool enabled = irq_local_save();
    return blocked && enabled && test.signaled && test.restored_irq &&
           !completion_try_wait(&test.event) && !timer_cancel();
}

bool sync_target_test(void)
{
    const struct thread *boot = thread_current();
    size_t free_pages = page_free_count();
    return test_mutex() && test_completion() && page_free_count() == free_pages &&
           boot->task->thread_count == 1;
}

#include <cos/sched.h>

#include <cos/heap.h>
#include <cos/irq.h>
#include <cos/timer.h>
#include <stdatomic.h>

struct fifo_test {
    struct wait_queue queue;
    unsigned int permits;
    unsigned int order[3];
    unsigned int completed;
    bool valid;
};

struct waiter {
    struct fifo_test *test;
    const struct thread *thread;
    unsigned int id;
};

static bool permit_available(void *context)
{
    struct fifo_test *test = context;
    if (irq_local_save()) {
        test->valid = false;
    }
    return test->permits != 0;
}

static void wait_for_permit(void *argument)
{
    struct waiter *waiter = argument;
    struct fifo_test *test = waiter->test;
    bool entered_enabled = irq_local_save();
    const struct thread *self = thread_current();
    waiter->thread = self;
    bool ready = wait_queue_wait(&test->queue, permit_available, test);
    bool returned_enabled = irq_local_save();
    if (ready && entered_enabled && !returned_enabled && thread_current() == self &&
        self->state == THREAD_RUNNING && test->permits != 0 &&
        test->completed < sizeof(test->order) / sizeof(test->order[0])) {
        --test->permits;
        test->order[test->completed++] = waiter->id;
    } else {
        test->valid = false;
    }
    waiter->thread = NULL;
    irq_local_restore(entered_enabled);
}

static bool in_state(const struct waiter *waiter, enum thread_state state)
{
    return waiter->thread != NULL && waiter->thread->state == state;
}

static bool test_fifo(void)
{
    struct fifo_test test = {.valid = true};
    struct waiter first = {.test = &test, .id = 1};
    struct waiter second = {.test = &test, .id = 2};
    if (!thread_create(wait_for_permit, &first)) {
        return false;
    }
    if (!thread_create(wait_for_permit, &second)) {
        test.permits = 1;
        thread_yield();
        return false;
    }

    thread_yield();
    bool blocked = in_state(&first, THREAD_BLOCKED) && in_state(&second, THREAD_BLOCKED);
    bool notified = wait_queue_wake_one(&test.queue);
    bool first_ready = in_state(&first, THREAD_READY) && in_state(&second, THREAD_BLOCKED);

    /* There is still no permit. The first waiter must rejoin behind the second. */
    thread_yield();
    bool requeued = test.completed == 0 && in_state(&first, THREAD_BLOCKED) &&
                    in_state(&second, THREAD_BLOCKED);
    test.permits = 2;
    bool woke_second = wait_queue_wake_one(&test.queue) && in_state(&second, THREAD_READY) &&
                       in_state(&first, THREAD_BLOCKED);
    bool woke_first = wait_queue_wake_one(&test.queue) && in_state(&first, THREAD_READY);
    bool empty = !wait_queue_wake_one(&test.queue);
    thread_yield();

    /* Publishing before the wait is safe even though the empty queue wakes nobody. */
    test.permits = 1;
    bool early = !wait_queue_wake_one(&test.queue);
    if (!thread_create(wait_for_permit, &first)) {
        return false;
    }
    thread_yield();
    return blocked && notified && first_ready && requeued && woke_second && woke_first &&
           empty && early && test.valid && test.completed == 3 && test.permits == 0 &&
           test.order[0] == 2 && test.order[1] == 1 && test.order[2] == 1;
}

struct irq_wait_test {
    struct wait_queue queue;
    const struct thread *idle;
    bool attempted;
    bool armed;
    bool ready;
    bool woke;
    bool restored;
    atomic_bool done;
};

static void publish_from_irq(void *context)
{
    struct irq_wait_test *test = context;
    bool masked = !irq_local_save();
    test->ready = true;
    bool woke = wait_queue_wake_one(&test->queue);
    test->woke = masked && woke && thread_current() == test->idle && !irq_local_save();
}

static bool irq_ready(void *context)
{
    struct irq_wait_test *test = context;
    if (!test->attempted) {
        /* Make the IRQ due at the first check, before the waiter is queued. */
        test->attempted = true;
        uint64_t now;
        test->armed = timer_read(&now) && timer_arm(now, publish_from_irq, test);
    }
    return test->ready;
}

static void wait_for_irq(void *argument)
{
    struct irq_wait_test *test = argument;
    bool ready = wait_queue_wait(&test->queue, irq_ready, test);
    bool enabled = irq_local_save();
    test->restored = ready && enabled && test->woke;
    test->done = true;
    irq_local_restore(enabled);
}

static bool test_irq_wake(const struct thread *idle)
{
    struct irq_wait_test test = {.idle = idle};
    if (!thread_create(wait_for_irq, &test)) {
        return false;
    }
    thread_yield();

    if (!test.armed || test.ready) {
        timer_cancel();
        test.ready = true;
        wait_queue_wake_one(&test.queue);
        thread_yield();
        return false;
    }

    /* The boot thread is idle. Only an IRQ and the scheduler can finish the test. */
    irq_local_restore(true);
    while (!test.done) {
    }
    bool enabled = irq_local_save();
    return enabled && test.restored && !timer_cancel() && !wait_queue_wake_one(&test.queue);
}

bool sched_wait_target_test(void)
{
    const struct thread *idle = thread_current();
    size_t free_pages = page_free_count();
    struct heap_stats before, after;
    kheap_read_stats(&before);

    struct fifo_test ready = {.permits = 1, .valid = true};
    bool passed = !wait_queue_wait(&ready.queue, permit_available, &ready) &&
                  !wait_queue_wait(NULL, permit_available, &ready) &&
                  !wait_queue_wait(&ready.queue, NULL, NULL) && !wait_queue_wake_one(NULL) &&
                  test_fifo() && test_irq_wake(idle);
    kheap_read_stats(&after);
    return passed && thread_current() == idle && idle->state == THREAD_RUNNING &&
           idle->task->thread_count == 1 && idle->task->threads == idle &&
           page_free_count() == free_pages && before.live_objects == after.live_objects &&
           before.live_bytes == after.live_bytes && before.slab_pages == after.slab_pages &&
           before.large_pages == after.large_pages;
}

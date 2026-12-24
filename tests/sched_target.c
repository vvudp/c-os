#include <cos/sched.h>

#include <cos/heap.h>
#include <cos/irq.h>
#include <cos/timer.h>
#include <stdatomic.h>

extern bool sched_probe_yield(uintptr_t seed);
extern bool sched_probe_preempt(const _Atomic unsigned int *progress, unsigned int target);

struct sched_test {
    const struct thread *boot;
    unsigned int trace[9];
    size_t length;
    unsigned int completed;
    bool valid;
};

struct worker {
    struct sched_test *test;
    unsigned int id;
    unsigned int steps;
    bool explicit_exit;
};

static void run_worker(void *argument)
{
    struct worker *worker = argument;
    struct sched_test *test = worker->test;
    const struct thread *self = thread_current();
    uintptr_t stack_marker = 0;
    uintptr_t stack_address = (uintptr_t)&stack_marker;
    uintptr_t bottom = (uintptr_t)self->stack;

    bool enabled = irq_local_save();
    irq_local_restore(enabled);
    if (!enabled || self == test->boot || self->task != test->boot->task ||
        self->state != THREAD_RUNNING || stack_address < bottom ||
        stack_address - bottom >= 4 * PAGE_SIZE) {
        test->valid = false;
        return;
    }

    for (unsigned int step = 0; step < worker->steps; ++step) {
        if (test->length == sizeof(test->trace) / sizeof(test->trace[0])) {
            test->valid = false;
            return;
        }
        test->trace[test->length++] = 10 * worker->id + step;
        if (step + 1 < worker->steps) {
            /* Each worker deliberately chooses a different pre-yield IRQ state. */
            bool expect_enabled = worker->id != 2;
            irq_local_restore(expect_enabled);
            stack_marker = 0x1000 * worker->id + 16 * step;
            bool preserved = sched_probe_yield(stack_marker);
            bool restored = irq_local_save();
            irq_local_restore(true);
            if (!preserved || restored != expect_enabled || thread_current() != self ||
                stack_marker != 0x1000 * worker->id + 16 * step) {
                test->valid = false;
                return;
            }
        }
    }

    test->completed |= 1U << worker->id;
    if (worker->explicit_exit) {
        thread_exit();
    }
}

static bool run_round(const struct thread *boot)
{
    static const unsigned int expected[] = {10, 20, 30, 11, 21, 31, 12, 32, 33};
    struct sched_test test = {.boot = boot, .valid = true};
    struct worker workers[] = {
        {&test, 1, 3, false}, {&test, 2, 2, true}, {&test, 3, 4, false},
    };
    bool created = true;
    for (size_t i = 0; i < sizeof(workers) / sizeof(workers[0]); ++i) {
        if (!thread_create(run_worker, &workers[i])) {
            created = false;
            break;
        }
    }
    bool membership = boot->task->thread_count == 4;
    thread_yield();
    if (!created || !membership || !test.valid || test.completed != 0x0e ||
        test.length != sizeof(expected) / sizeof(expected[0])) {
        return false;
    }
    for (size_t i = 0; i < test.length; ++i) {
        if (test.trace[i] != expected[i]) {
            return false;
        }
    }

    return thread_current() == boot && boot->state == THREAD_RUNNING &&
           boot->task->thread_count == 1 && boot->task->threads == boot;
}

bool sched_target_test(void)
{
    const struct thread *boot = thread_current();
    struct heap_stats before, after;
    kheap_read_stats(&before);
    size_t free_pages = page_free_count();

    thread_yield(); /* An empty queue leaves the idle/bootstrap context in place. */
    bool passed = boot != NULL && thread_current() == boot && boot->task->thread_count == 1 &&
                  boot->task->address_space == address_space_current() &&
                  !thread_create(NULL, NULL) && run_round(boot) && run_round(boot);
    bool enabled = irq_local_save();
    irq_local_restore(enabled);
    kheap_read_stats(&after);
    return passed && !enabled && page_free_count() == free_pages &&
           before.live_objects == after.live_objects && before.live_bytes == after.live_bytes &&
           before.slab_pages == after.slab_pages && before.large_pages == after.large_pages;
}

struct preempt_test {
    uint64_t interval;
    _Atomic unsigned int progress;
    unsigned int timer_calls;
    bool first_valid;
    bool second_valid;
};

enum preempt_progress {
    FIRST_WAITING = 1,
    SECOND_WAITING,
    FIRST_RESUMED,
    PREEMPT_DONE,
};

static void preempt_one_shot(void *argument)
{
    struct preempt_test *test = argument;
    ++test->timer_calls;
}

static void preempt_first(void *argument)
{
    struct preempt_test *test = argument;
    if (test->progress == PREEMPT_DONE) {
        return;
    }
    const struct thread *self = thread_current();
    bool enabled = irq_local_save();
    uint64_t start = 0;
    uint64_t now = 0;
    bool armed = timer_read(&start) && timer_arm(start, preempt_one_shot, test);

    if (armed) {
        do {
            timer_read(&now);
        } while (now - start < 2 * test->interval);
    }
    bool deferred = test->progress == 0 && test->timer_calls == 0;
    test->progress = FIRST_WAITING;
    bool preserved = sched_probe_preempt(&test->progress, SECOND_WAITING);
    bool restored = irq_local_save();
    bool delivered = test->timer_calls == 1;
    test->progress = FIRST_RESUMED;
    irq_local_restore(restored);

    /* Stay runnable until the second worker resumes its interrupted loop. */
    while (test->progress < PREEMPT_DONE) {
    }
    test->first_valid = enabled && armed && deferred && preserved && restored && delivered &&
                        thread_current() == self;
}

static void preempt_second(void *argument)
{
    struct preempt_test *test = argument;
    const struct thread *self = thread_current();
    while (test->progress < FIRST_WAITING) {
    }
    bool enabled = irq_local_save();
    test->progress = SECOND_WAITING;
    bool preserved = sched_probe_preempt(&test->progress, FIRST_RESUMED);
    bool restored = irq_local_save();
    test->second_valid = enabled && preserved && restored && thread_current() == self;
    test->progress = PREEMPT_DONE;
    irq_local_restore(restored);
    thread_exit();
}

bool sched_preempt_target_test(uint64_t interval)
{
    const struct thread *boot = thread_current();
    struct heap_stats before, after;
    kheap_read_stats(&before);
    size_t free_pages = page_free_count();
    struct preempt_test test = {.interval = interval};
    if (!thread_create(preempt_first, &test)) {
        return false;
    }
    if (!thread_create(preempt_second, &test)) {
        test.progress = PREEMPT_DONE;
        thread_yield();
        return false;
    }

    /* Even the bootstrap thread hands off to the workers without yielding. */
    bool preserved = sched_probe_preempt(&test.progress, PREEMPT_DONE);
    bool enabled = irq_local_save();
    kheap_read_stats(&after);
    return preserved && enabled && test.first_valid && test.second_valid && !timer_cancel() &&
           thread_current() == boot && boot->state == THREAD_RUNNING &&
           boot->task->thread_count == 1 && boot->task->threads == boot &&
           page_free_count() == free_pages && before.live_objects == after.live_objects &&
           before.live_bytes == after.live_bytes && before.slab_pages == after.slab_pages &&
           before.large_pages == after.large_pages;
}

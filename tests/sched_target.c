#include <cos/sched.h>

#include <cos/heap.h>
#include <cos/irq.h>

extern bool sched_probe_yield(uintptr_t seed);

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

#include <cos/workqueue.h>

#include <cos/heap.h>
#include <cos/irq.h>
#include <cos/sync.h>
#include <cos/timer.h>
#include <stdatomic.h>

struct queue_test {
    struct workqueue queue;
    struct workqueue other;
    struct work first;
    struct work from_irq;
    struct work rejected;
    struct completion entered;
    struct completion release;
    struct completion irq_published;
    unsigned int trace[4];
    size_t length;
    bool valid;
    bool irq_submit_ok;
};

struct job {
    struct queue_test *test;
    unsigned int id;
};

static void record_job(void *argument)
{
    const struct job *job = argument;
    struct queue_test *test = job->test;
    bool enabled = irq_local_save();
    if (enabled && test->length < sizeof(test->trace) / sizeof(test->trace[0])) {
        test->trace[test->length++] = job->id;
    } else {
        test->valid = false;
    }
    irq_local_restore(enabled);
}

static void hold_worker(void *argument)
{
    const struct job *job = argument;
    struct queue_test *test = job->test;
    record_job(argument);
    if (workqueue_flush(&test->queue) || workqueue_stop(&test->queue) ||
        workqueue_cancel(&test->queue, &test->first) ||
        workqueue_submit(&test->queue, &test->first)) {
        test->valid = false;
    }
    completion_signal(&test->entered);
    if (!completion_wait(&test->release)) {
        test->valid = false;
    }
}

static void submit_from_irq(void *argument)
{
    struct queue_test *test = argument;
    bool masked = !irq_local_save();
    bool submitted = workqueue_submit(&test->queue, &test->from_irq);
    test->irq_submit_ok = masked && submitted && !irq_local_save();
    completion_signal(&test->irq_published);
}

static void run_while_draining(void *argument)
{
    const struct job *job = argument;
    struct queue_test *test = job->test;
    record_job(argument);
    if (workqueue_submit(&test->queue, &test->rejected)) {
        test->valid = false;
    }
}

struct flush_test {
    struct workqueue *queue;
    struct completion entered;
    struct completion finished;
    bool drained;
};

static void flush_from_thread(void *argument)
{
    struct flush_test *test = argument;
    bool enabled = irq_local_save();
    completion_signal(&test->entered);
    test->drained = workqueue_flush(test->queue);
    completion_signal(&test->finished);
    irq_local_restore(enabled);
}

static bool exercise_workqueues(void)
{
    bool enabled = irq_local_save();
    struct queue_test test = {.valid = true};
    struct job jobs[] = {{&test, 1}, {&test, 2}, {&test, 3}, {&test, 4}};
    struct job canceled_job = {&test, 5};
    struct work canceled = {.run = record_job, .context = &canceled_job};
    struct work second = {.run = record_job, .context = &jobs[1]};
    struct work last = {.run = run_while_draining, .context = &jobs[3]};
    test.first = (struct work){.run = hold_worker, .context = &jobs[0]};
    test.from_irq = (struct work){.run = record_job, .context = &jobs[2]};
    test.rejected = (struct work){.run = record_job, .context = &jobs[3]};

    bool offline = !workqueue_submit(&test.queue, &test.first) && !workqueue_stop(&test.queue);
    if (!workqueue_start(&test.queue)) {
        irq_local_restore(enabled);
        return false;
    }
    if (!workqueue_start(&test.other)) {
        workqueue_stop(&test.queue);
        irq_local_restore(enabled);
        return false;
    }

    bool once = !workqueue_start(&test.queue);
    bool first = workqueue_submit(&test.queue, &test.first);
    bool queued = workqueue_submit(&test.queue, &canceled) &&
                  workqueue_submit(&test.queue, &second);
    bool duplicate = !workqueue_submit(&test.queue, &second) &&
                     !workqueue_submit(&test.other, &second) &&
                     !workqueue_cancel(&test.other, &second);
    bool removed = workqueue_cancel(&test.queue, &canceled) &&
                   !workqueue_cancel(&test.queue, &canceled) &&
                   workqueue_cancel(&test.queue, &second) &&
                   workqueue_submit(&test.queue, &second);
    bool entered = first && completion_wait(&test.entered);
    bool busy = entered && !workqueue_cancel(&test.queue, &test.first) &&
                !workqueue_submit(&test.other, &test.first);

    struct flush_test flush = {.queue = &test.queue};
    bool flusher = thread_create(flush_from_thread, &flush);
    bool waiting = flusher && completion_wait(&flush.entered);
    bool premature = waiting && completion_try_wait(&flush.finished);
    completion_signal(&test.release);
    bool flushed = workqueue_flush(&test.queue) && test.length == 2;
    bool both_flushed = flusher && (premature || completion_wait(&flush.finished)) && flush.drained;

    uint64_t now;
    bool armed = timer_read(&now) && timer_arm(now, submit_from_irq, &test);
    irq_local_restore(enabled);
    bool delivered = armed && completion_wait(&test.irq_published);
    bool flushed_irq = workqueue_flush(&test.queue);
    bool restored = irq_local_save();

    bool submitted = workqueue_submit(&test.queue, &last);
    bool stopped = workqueue_stop(&test.queue);
    bool stopped_other = workqueue_stop(&test.other);
    bool closed = !workqueue_submit(&test.queue, &test.rejected) &&
                  workqueue_flush(&test.queue);
    bool restarted = workqueue_start(&test.queue) && workqueue_stop(&test.queue);
    irq_local_restore(restored);
    return enabled && restored && offline && once && first && queued && duplicate && removed &&
           busy && waiting && !premature && flushed && both_flushed && delivered && flushed_irq &&
           test.irq_submit_ok &&
           submitted && stopped && stopped_other && closed && restarted && test.valid &&
           test.length == 4 && test.trace[0] == 1 && test.trace[1] == 2 &&
           test.trace[2] == 3 && test.trace[3] == 4;
}

struct controller_result {
    bool passed;
    atomic_bool finished;
};

static void workqueue_controller(void *argument)
{
    struct controller_result *result = argument;
    result->passed = exercise_workqueues();
    result->finished = true;
}

bool workqueue_target_test(void)
{
    const struct thread *boot = thread_current();
    struct heap_stats before, after;
    kheap_read_stats(&before);
    size_t free_pages = page_free_count();
    struct controller_result result = {0};
    if (!thread_create(workqueue_controller, &result)) {
        return false;
    }

    irq_local_restore(true);
    thread_yield();
    while (!result.finished) {
    }
    bool enabled = irq_local_save();
    kheap_read_stats(&after);
    return enabled && result.passed && boot->task->thread_count == 1 &&
           page_free_count() == free_pages && before.live_objects == after.live_objects &&
           before.live_bytes == after.live_bytes && before.slab_pages == after.slab_pages &&
           before.large_pages == after.large_pages;
}

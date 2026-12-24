#include <cos/workqueue.h>

static bool queue_idle(void *context)
{
    const struct workqueue *queue = context;
    return queue->head == NULL && queue->running == NULL;
}

/* Thread context with local IRQs masked, including pending-item cancellation. */
static void notify_if_drained(struct workqueue *queue)
{
    if (queue_idle(queue)) {
        while (wait_queue_wake_first_locked(&queue->drained) != NULL) {
        }
    }
}

static bool work_available(void *context)
{
    const struct workqueue *queue = context;
    return queue->head != NULL || queue->state == WORKQUEUE_DRAINING;
}

static void run_workqueue(void *context)
{
    struct workqueue *queue = context;
    sched_lock();
    queue->worker = thread_current();

    for (;;) {
        if (!wait_queue_wait_locked(&queue->available, work_available, queue)) {
            __builtin_trap();
        }
        struct work *work = queue->head;
        if (work == NULL) {
            queue->worker = NULL;
            queue->state = WORKQUEUE_EXITED;
            wait_queue_wake_first_locked(&queue->stopped);
            thread_exit_locked();
        }

        queue->head = work->next;
        if (queue->head == NULL) {
            queue->tail = NULL;
        }
        work->next = NULL;
        queue->running = work;
        sched_unlock(true);
        work->run(work->context);
        sched_lock();
        work->queue = NULL;
        queue->running = NULL;
        notify_if_drained(queue);
    }
}

bool workqueue_start(struct workqueue *queue)
{
    if (queue == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    if (queue->state != WORKQUEUE_OFFLINE) {
        sched_unlock(enabled);
        return false;
    }
    queue->state = WORKQUEUE_STARTING;
    sched_unlock(enabled);

    bool started = thread_create(run_workqueue, queue);
    enabled = sched_lock();
    queue->state = started ? WORKQUEUE_ACCEPTING : WORKQUEUE_OFFLINE;
    sched_unlock(enabled);
    return started;
}

bool workqueue_submit(struct workqueue *queue, struct work *work)
{
    if (queue == NULL || work == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    bool submitted = queue->state == WORKQUEUE_ACCEPTING && work->queue == NULL &&
                     work->run != NULL;
    if (submitted) {
        work->queue = queue;
        work->next = NULL;
        if (queue->tail == NULL) {
            queue->head = work;
        } else {
            queue->tail->next = work;
        }
        queue->tail = work;
        wait_queue_wake_first_locked(&queue->available);
    }
    sched_unlock(enabled);
    return submitted;
}

bool workqueue_cancel(struct workqueue *queue, struct work *work)
{
    if (queue == NULL || work == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    bool pending = work->queue == queue && queue->running != work;
    if (pending) {
        struct work *previous = NULL;
        struct work **link = &queue->head;
        while (*link != work) {
            previous = *link;
            link = &previous->next;
        }
        *link = work->next;
        if (queue->tail == work) {
            queue->tail = previous;
        }
        work->next = NULL;
        work->queue = NULL;
        notify_if_drained(queue);
    }
    sched_unlock(enabled);
    return pending;
}

bool workqueue_flush(struct workqueue *queue)
{
    if (queue == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    bool drained = queue_idle(queue) ||
                   (queue->worker != thread_current() &&
                    wait_queue_wait_locked(&queue->drained, queue_idle, queue));
    sched_unlock(enabled);
    return drained;
}

static bool worker_exited(void *context)
{
    struct workqueue *queue = context;
    /* This runs only after the wait operation has validated that it can block. */
    if (queue->state == WORKQUEUE_ACCEPTING) {
        queue->state = WORKQUEUE_DRAINING;
        wait_queue_wake_first_locked(&queue->available);
    }
    return queue->state == WORKQUEUE_EXITED;
}

bool workqueue_stop(struct workqueue *queue)
{
    if (queue == NULL) {
        return false;
    }

    bool enabled = sched_lock();
    bool stopped = queue->state == WORKQUEUE_ACCEPTING && queue->worker != thread_current() &&
                   wait_queue_wait_locked(&queue->stopped, worker_exited, queue);
    if (stopped) {
        queue->state = WORKQUEUE_OFFLINE;
    }
    sched_unlock(enabled);
    return stopped;
}

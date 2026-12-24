#ifndef COS_WORKQUEUE_H
#define COS_WORKQUEUE_H

#include <cos/sched.h>

struct workqueue;

typedef void (*work_fn)(void *context);

struct work {
    work_fn run;
    void *context;
    struct work *next;
    struct workqueue *queue;
};

enum workqueue_state {
    WORKQUEUE_OFFLINE,
    WORKQUEUE_STARTING,
    WORKQUEUE_ACCEPTING,
    WORKQUEUE_DRAINING,
    WORKQUEUE_EXITED,
};

struct workqueue {
    enum workqueue_state state;
    const struct thread *worker;
    struct work *head;
    struct work *tail;
    struct work *running;
    struct wait_queue available;
    struct wait_queue drained;
    struct wait_queue stopped;
};

/*
 * Zero-initialize the caller-owned queue. Start from boot or thread context.
 * One kernel worker runs callbacks in FIFO order with IRQs enabled. A callback
 * may block but must return, preserve the worker's IRQ/address-space state,
 * and avoid dependencies on later jobs in the same queue.
 */
bool workqueue_start(struct workqueue *queue);

/*
 * Initialize a caller-owned item with .run and .context, leaving its queue
 * links zero. Submit is allocation-free and IRQ-safe. It rejects a stopped
 * queue or an item that is already queued or running on any queue. Keep the
 * item and its context valid and unchanged until it has finished or been
 * canceled. The caller must coordinate resubmissions before reclaiming an
 * item. Keep the queue valid through stop and until all callers are done.
 */
bool workqueue_submit(struct workqueue *queue, struct work *work);

/* Thread context. Cancel returns true only if it removed a pending item. */
bool workqueue_cancel(struct workqueue *queue, struct work *work);

/*
 * Flush waits for an empty queue and no running callback. Concurrent submits
 * can extend the wait. Stop closes submissions, drains accepted work, and
 * waits for worker exit. An already stopping or stopped queue rejects stop.
 * A successfully stopped queue can be started again.
 * Stop and a blocking flush require a non-idle thread. A worker cannot flush
 * or stop its own queue. All operations preserve the caller's IRQ state.
 */
bool workqueue_flush(struct workqueue *queue);
bool workqueue_stop(struct workqueue *queue);

#endif

#include <cos/timer.h>

#include <cos/irq.h>
#include <cos/cpu.h>
#include <stddef.h>

struct timer_event {
    uint64_t deadline;
    timer_callback_t callback;
    void *context;
};

struct local_timer {
    const struct timer_ops *ops;
    uint64_t programmed_deadline;
    struct timer_event event;
    struct {
        uint64_t interval;
        uint64_t deadline;
        void (*callback)(void);
    } tick;
};

static struct local_timer timers[COS_MAX_CPUS];

static struct local_timer *local_timer(void)
{
    return &timers[cpu_index()];
}

/* Mask the source while changing the comparator. A failed write leaves it unchanged. */
static bool program_deadline(struct local_timer *timer, uint64_t deadline, bool was_enabled)
{
    timer->ops->set_irq_enabled(false);
    bool programmed = timer->ops->set_deadline(deadline);
    if (programmed) {
        timer->programmed_deadline = deadline;
    }
    timer->ops->set_irq_enabled(programmed || was_enabled);
    return programmed;
}

static void timer_interrupt(void *context)
{
    struct local_timer *timer = context;

    if (timer->tick.callback == NULL && timer->event.callback == NULL) {
        timer->ops->set_irq_enabled(false);
        return;
    }

    uint64_t now = timer->ops->read_ticks();
    if (now < timer->programmed_deadline) {
        return;
    }

    timer->ops->set_irq_enabled(false);
    struct timer_event expired = {0};
    if (timer->event.callback != NULL && now >= timer->event.deadline) {
        expired = timer->event;
        timer->event = (struct timer_event){0};
    }

    void (*elapsed)(void) = NULL;
    if (timer->tick.callback != NULL && now >= timer->tick.deadline) {
        elapsed = timer->tick.callback;
        if (timer->tick.interval > UINT64_MAX - now) {
            timer->tick.callback = NULL;
        } else {
            timer->tick.deadline = now + timer->tick.interval;
        }
    }

    if (timer->tick.callback != NULL || timer->event.callback != NULL) {
        uint64_t deadline = timer->tick.callback == NULL ||
                            (timer->event.callback != NULL && timer->event.deadline < timer->tick.deadline)
                                ? timer->event.deadline : timer->tick.deadline;
        if (!program_deadline(timer, deadline, false)) {
            __builtin_trap();
        }
    }

    if (elapsed != NULL) {
        elapsed();
    }
    if (expired.callback != NULL) {
        expired.callback(expired.context);
    }
}

bool timer_bind(const struct timer_ops *ops)
{
    struct local_timer *timer = local_timer();
    if (timer->ops != NULL || ops == NULL || ops->read_ticks == NULL ||
        ops->set_deadline == NULL || ops->set_irq_enabled == NULL) {
        return false;
    }

    ops->set_irq_enabled(false);
    if (!irq_register(IRQ_LOCAL_TIMER, timer_interrupt, timer)) {
        return false;
    }

    timer->ops = ops;
    return true;
}

bool timer_read(uint64_t *ticks)
{
    struct local_timer *timer = local_timer();
    if (timer->ops == NULL || ticks == NULL) {
        return false;
    }

    *ticks = timer->ops->read_ticks();
    return true;
}

bool timer_arm(uint64_t deadline, timer_callback_t callback, void *context)
{
    struct local_timer *timer = local_timer();
    if (timer->ops == NULL || callback == NULL) {
        return false;
    }

    bool enabled = irq_local_save();
    bool ticking = timer->tick.callback != NULL;
    bool armed = timer->event.callback == NULL &&
                 ((ticking && timer->tick.deadline <= deadline) || program_deadline(timer, deadline, ticking));
    if (armed) {
        timer->event = (struct timer_event){deadline, callback, context};
    }
    irq_local_restore(enabled);
    return armed;
}

bool timer_cancel(void)
{
    struct local_timer *timer = local_timer();
    bool enabled = irq_local_save();
    bool pending = timer->event.callback != NULL;
    if (pending) {
        /* A canceled earlier compare may interrupt once before the next tick. */
        if (timer->tick.callback == NULL) {
            timer->ops->set_irq_enabled(false);
        }
        timer->event = (struct timer_event){0};
    }
    irq_local_restore(enabled);
    return pending;
}

bool timer_start_tick(uint64_t interval, void (*callback)(void))
{
    struct local_timer *timer = local_timer();
    if (timer->ops == NULL || interval == 0 || callback == NULL) {
        return false;
    }

    bool enabled = irq_local_save();
    uint64_t now = timer->ops->read_ticks();
    bool started = false;
    if (timer->tick.callback == NULL && interval <= UINT64_MAX - now) {
        uint64_t deadline = now + interval;
        bool pending = timer->event.callback != NULL;
        started = (pending && timer->event.deadline <= deadline) || program_deadline(timer, deadline, pending);
        if (started) {
            timer->tick.interval = interval;
            timer->tick.deadline = deadline;
            timer->tick.callback = callback;
        }
    }
    irq_local_restore(enabled);
    return started;
}

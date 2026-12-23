#include <cos/timer.h>

#include <cos/irq.h>
#include <stddef.h>

struct timer_event {
    uint64_t deadline;
    timer_callback_t callback;
    void *context;
};

static const struct timer_ops *clock_ops;
static struct timer_event event;

static void timer_interrupt(void *context)
{
    (void)context;

    if (event.callback == NULL) {
        clock_ops->set_irq_enabled(false);
        return;
    }

    if (clock_ops->read_ticks() < event.deadline) {
        return;
    }

    clock_ops->set_irq_enabled(false);
    struct timer_event expired = event;
    event = (struct timer_event){0};
    expired.callback(expired.context);
}

bool timer_bind(const struct timer_ops *ops)
{
    if (clock_ops != NULL || ops == NULL || ops->read_ticks == NULL ||
        ops->set_deadline == NULL || ops->set_irq_enabled == NULL) {
        return false;
    }

    ops->set_irq_enabled(false);
    if (!irq_register(IRQ_LOCAL_TIMER, timer_interrupt, NULL)) {
        return false;
    }

    clock_ops = ops;
    return true;
}

bool timer_read(uint64_t *ticks)
{
    if (clock_ops == NULL || ticks == NULL) {
        return false;
    }

    *ticks = clock_ops->read_ticks();
    return true;
}

bool timer_arm(uint64_t deadline, timer_callback_t callback, void *context)
{
    if (clock_ops == NULL || callback == NULL) {
        return false;
    }

    bool enabled = irq_local_save();
    bool armed = event.callback == NULL && clock_ops->set_deadline(deadline);
    if (armed) {
        event = (struct timer_event){deadline, callback, context};
        clock_ops->set_irq_enabled(true);
    }
    irq_local_restore(enabled);
    return armed;
}

bool timer_cancel(void)
{
    bool enabled = irq_local_save();
    bool pending = event.callback != NULL;
    if (pending) {
        clock_ops->set_irq_enabled(false);
        event = (struct timer_event){0};
    }
    irq_local_restore(enabled);
    return pending;
}

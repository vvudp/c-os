#ifndef COS_TIMER_H
#define COS_TIMER_H

#include <stdbool.h>
#include <stdint.h>

struct timer_ops {
    uint64_t (*read_ticks)(void);
    bool (*set_deadline)(uint64_t deadline);
    void (*set_irq_enabled)(bool enabled);
};

typedef void (*timer_callback_t)(void *context);

/*
 * Bind once at boot with local IRQs disabled. The ops table has static lifetime.
 * Clock reads and absolute deadlines share the hardware tick units.
 */
bool timer_bind(const struct timer_ops *ops);

/*
 * Single-hart one-shot timer. A pending event makes another arm fail.
 * The caller owns the context until cancellation or the callback returns.
 * The callback runs in IRQ context after its event is removed and may rearm.
 * Cancellation and expiry both mask the source before releasing the event.
 * These APIs preserve the caller's local interrupt state.
 */
bool timer_read(uint64_t *ticks);
bool timer_arm(uint64_t deadline, timer_callback_t callback, void *context);
bool timer_cancel(void);

#endif

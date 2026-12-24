#ifndef COS_TIMER_H
#define COS_TIMER_H

#include <stdbool.h>
#include <stdint.h>

struct timer_ops {
    uint64_t (*read_ticks)(void);
    /* Failure preserves the programmed deadline. */
    bool (*set_deadline)(uint64_t deadline);
    void (*set_irq_enabled)(bool enabled);
};

typedef void (*timer_callback_t)(void *context);

/*
 * Bind once per CPU at boot with IRQs disabled. The ops table has static lifetime.
 * Clock reads and absolute deadlines share the hardware tick units.
 */
bool timer_bind(const struct timer_ops *ops);

/*
 * Per-CPU one-shot timer. A pending event makes another arm on that CPU fail.
 * Cancel an event on the CPU on which it was armed.
 * The caller owns the context until cancellation or the callback returns.
 * The callback runs in IRQ context after its event is removed and may rearm.
 * A periodic tick can share the source with the one-shot event.
 * These APIs preserve the caller's local interrupt state.
 */
bool timer_read(uint64_t *ticks);
bool timer_arm(uint64_t deadline, timer_callback_t callback, void *context);
bool timer_cancel(void);

/* Start one periodic tick source in hardware tick units. Its callback has the
 * same IRQ rules. Late ticks coalesce, with the next deadline based on now.
 */
bool timer_start_tick(uint64_t interval, void (*callback)(void));

#endif

#include <cos/irq.h>
#include <cos/timer.h>

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

static bool local_enabled;
static bool source_enabled;
static bool program_ok;
static uint64_t now;
static uint64_t programmed;
static unsigned int callback_count;

bool irq_local_save(void)
{
    bool enabled = local_enabled;
    local_enabled = false;
    return enabled;
}

void irq_local_restore(bool enabled)
{
    local_enabled = enabled;
}

static uint64_t read_ticks(void)
{
    return now;
}

static bool set_deadline(uint64_t deadline)
{
    assert(!local_enabled && !source_enabled);
    if (!program_ok) {
        return false;
    }
    programmed = deadline;
    return true;
}

static void set_irq_enabled(bool enabled)
{
    assert(!local_enabled);
    source_enabled = enabled;
}

static void wrong_handler(void *context)
{
    (void)context;
    assert(false);
}

static void tick(void *context)
{
    unsigned int *count = context;

    assert(!local_enabled && !source_enabled);
    ++*count;
    if (*count == 1) {
        assert(timer_arm(now + 10, tick, count));
    }
}

int main(void)
{
    static const struct timer_ops ops = {read_ticks, set_deadline, set_irq_enabled};
    uint64_t ticks;

    assert(!timer_read(&ticks) && !timer_arm(1, tick, &callback_count));
    assert(!timer_cancel() && !timer_bind(NULL));
    assert(irq_register(IRQ_LOCAL_TIMER, wrong_handler, NULL));
    assert(!timer_bind(&ops) && !source_enabled && !timer_read(&ticks));
    assert(irq_unregister(IRQ_LOCAL_TIMER));
    assert(timer_bind(&ops) && !timer_bind(&ops));
    assert(!irq_register(IRQ_LOCAL_TIMER, wrong_handler, NULL));

    local_enabled = true;
    assert(!timer_arm(10, tick, &callback_count));
    assert(local_enabled && !source_enabled && !timer_cancel());
    program_ok = true;
    assert(timer_arm(10, tick, &callback_count) && local_enabled && source_enabled);
    assert(!timer_arm(20, tick, &callback_count) && programmed == 10);
    assert(timer_cancel() && local_enabled && !source_enabled);
    assert(!timer_cancel());

    assert(timer_arm(20, tick, &callback_count));
    bool enabled = irq_local_save();
    now = 19;
    assert(timer_read(&ticks) && ticks == 19);
    assert(irq_dispatch(IRQ_LOCAL_TIMER) && callback_count == 0 && source_enabled);
    now = 20;
    assert(irq_dispatch(IRQ_LOCAL_TIMER));
    assert(callback_count == 1 && source_enabled && programmed == 30);
    now = 30;
    assert(irq_dispatch(IRQ_LOCAL_TIMER) && callback_count == 2 && !source_enabled);
    assert(irq_dispatch(IRQ_LOCAL_TIMER) && callback_count == 2 && !source_enabled);
    irq_local_restore(enabled);
    assert(local_enabled);
    puts("IRQ and timer tests passed");
    return 0;
}

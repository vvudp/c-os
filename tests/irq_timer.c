#include <cos/irq.h>
#include <cos/timer.h>
#include <cos/cpu.h>

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

static bool local_enabled;
static bool source_enabled;
static bool program_ok;
static uint64_t now;
static uint64_t programmed;
static unsigned int callback_count;

unsigned int cpu_index(void)
{
    return 0;
}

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

static unsigned int periodic_count;

static void periodic_tick(void)
{
    assert(!local_enabled);
    ++periodic_count;
}

static void count_one_shot(void *context)
{
    unsigned int *count = context;
    assert(!local_enabled);
    ++*count;
}

static void test_shared_timer(void)
{
    unsigned int one_shot_count = 0;
    assert(!timer_start_tick(0, periodic_tick) && !timer_start_tick(10, NULL));
    assert(!timer_start_tick(UINT64_MAX, periodic_tick) && local_enabled && !source_enabled);
    assert(timer_arm(45, count_one_shot, &one_shot_count));

    program_ok = false;
    assert(!timer_start_tick(10, periodic_tick) && local_enabled && source_enabled);
    assert(programmed == 45);
    program_ok = true;
    assert(timer_start_tick(10, periodic_tick) && local_enabled && source_enabled);
    assert(!timer_start_tick(10, periodic_tick) && programmed == 40);

    bool enabled = irq_local_save();
    now = 40;
    assert(irq_dispatch(IRQ_LOCAL_TIMER) && periodic_count == 1 && one_shot_count == 0);
    assert(programmed == 45 && source_enabled && timer_cancel());
    now = 45;
    assert(irq_dispatch(IRQ_LOCAL_TIMER) && periodic_count == 1 && one_shot_count == 0);
    assert(programmed == 50 && source_enabled);

    program_ok = false;
    assert(!timer_arm(46, count_one_shot, &one_shot_count) && programmed == 50 && source_enabled);
    assert(timer_arm(50, count_one_shot, &one_shot_count));
    program_ok = true;
    now = 69;
    assert(irq_dispatch(IRQ_LOCAL_TIMER) && periodic_count == 2 && one_shot_count == 1);
    assert(programmed == 79 && source_enabled && !timer_cancel());

    assert(timer_arm(70, count_one_shot, &one_shot_count) && programmed == 70);
    now = 70;
    assert(irq_dispatch(IRQ_LOCAL_TIMER) && periodic_count == 2 && one_shot_count == 2);
    assert(programmed == 79 && source_enabled);
    irq_local_restore(enabled);
    assert(local_enabled);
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
    program_ok = false;
    assert(irq_dispatch(IRQ_LOCAL_TIMER) && callback_count == 0 && source_enabled);
    program_ok = true;
    now = 20;
    assert(irq_dispatch(IRQ_LOCAL_TIMER));
    assert(callback_count == 1 && source_enabled && programmed == 30);
    now = 30;
    assert(irq_dispatch(IRQ_LOCAL_TIMER) && callback_count == 2 && !source_enabled);
    assert(irq_dispatch(IRQ_LOCAL_TIMER) && callback_count == 2 && !source_enabled);
    irq_local_restore(enabled);
    assert(local_enabled);
    test_shared_timer();
    puts("IRQ and timer tests passed");
    return 0;
}

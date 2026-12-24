#include <cos/irq.h>
#include <cos/cpu.h>

#include <stddef.h>

struct irq_entry {
    irq_handler_t handler;
    void *context;
};

static struct irq_entry irq_entries[COS_MAX_CPUS][IRQ_LINE_COUNT];

bool irq_register(unsigned int line, irq_handler_t handler, void *context)
{
    if (line >= IRQ_LINE_COUNT || handler == NULL) {
        return false;
    }

    bool enabled = irq_local_save();
    bool available = irq_entries[cpu_index()][line].handler == NULL;
    if (available) {
        irq_entries[cpu_index()][line] = (struct irq_entry){handler, context};
    }
    irq_local_restore(enabled);
    return available;
}

bool irq_unregister(unsigned int line)
{
    if (line >= IRQ_LINE_COUNT) {
        return false;
    }

    bool enabled = irq_local_save();
    bool registered = irq_entries[cpu_index()][line].handler != NULL;
    irq_entries[cpu_index()][line] = (struct irq_entry){0};
    irq_local_restore(enabled);
    return registered;
}

bool irq_dispatch(unsigned int line)
{
    if (line >= IRQ_LINE_COUNT) {
        return false;
    }
    const struct irq_entry *entry = &irq_entries[cpu_index()][line];
    if (entry->handler == NULL) {
        return false;
    }
    entry->handler(entry->context);
    return true;
}

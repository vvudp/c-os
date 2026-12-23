#include <cos/irq.h>

#include <stddef.h>

struct irq_entry {
    irq_handler_t handler;
    void *context;
};

static struct irq_entry irq_entries[IRQ_LINE_COUNT];

bool irq_register(unsigned int line, irq_handler_t handler, void *context)
{
    if (line >= IRQ_LINE_COUNT || handler == NULL) {
        return false;
    }

    bool enabled = irq_local_save();
    bool available = irq_entries[line].handler == NULL;
    if (available) {
        irq_entries[line] = (struct irq_entry){handler, context};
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
    bool registered = irq_entries[line].handler != NULL;
    irq_entries[line] = (struct irq_entry){0};
    irq_local_restore(enabled);
    return registered;
}

bool irq_dispatch(unsigned int line)
{
    if (line >= IRQ_LINE_COUNT || irq_entries[line].handler == NULL) {
        return false;
    }

    irq_entries[line].handler(irq_entries[line].context);
    return true;
}

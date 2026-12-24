#ifndef COS_IRQ_H
#define COS_IRQ_H

#include <stdbool.h>

enum {
    IRQ_LOCAL_TIMER = 0,
    IRQ_LINE_COUNT = 32,
};

typedef void (*irq_handler_t)(void *context);

/* Save and disable local IRQs. Restore the returned state on the same CPU. */
bool irq_local_save(void);
void irq_local_restore(bool enabled);

/*
 * Per-CPU registry. Register on the CPU that receives the source before
 * enabling it. Mask the source on that CPU before unregistering. The caller
 * owns context until unregister completes.
 * Dispatch runs with IRQs disabled. A handler must not sleep, enable local
 * IRQs, or modify the registry.
 */
bool irq_register(unsigned int line, irq_handler_t handler, void *context);
bool irq_unregister(unsigned int line);
bool irq_dispatch(unsigned int line);

#endif

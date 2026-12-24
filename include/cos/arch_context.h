#ifndef COS_ARCH_CONTEXT_H
#define COS_ARCH_CONTEXT_H

#include <stddef.h>

/* Build a resumable context on stack. The entry function must never return. */
void *arch_context_build(void *stack, size_t size, void (*entry)(void));

/* Called with local IRQs masked at a normal C call boundary. */
void arch_context_switch(void **previous, void *next);

#endif

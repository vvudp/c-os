#ifndef COS_CPU_H
#define COS_CPU_H

#include <stdint.h>

#define COS_MAX_CPUS 8U

/* Stable logical index of the executing CPU. Bit n denotes logical CPU n. */
unsigned int cpu_index(void);
uint64_t cpu_online_mask(void);
void cpu_reschedule(unsigned int index);
/* Wait for a local interrupt. May return spuriously. */
void cpu_wait_interrupt(void);

#endif

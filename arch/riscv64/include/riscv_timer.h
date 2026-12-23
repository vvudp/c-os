#ifndef COS_RISCV64_TIMER_H
#define COS_RISCV64_TIMER_H

#include <stdbool.h>

/* Requires a working S-mode trap vector and local IRQs disabled. */
bool riscv_timer_init(void);

#endif

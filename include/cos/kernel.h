#ifndef COS_KERNEL_H
#define COS_KERNEL_H

#include <stdbool.h>

/* Boot CPU only, after stack and BSS initialization. Returns false on boot failure. */
bool kernel_main(void);

#endif

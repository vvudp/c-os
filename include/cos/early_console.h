#ifndef COS_EARLY_CONSOLE_H
#define COS_EARLY_CONSOLE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Borrow a NUL-terminated string for the duration of the call. Returns false
 * after a transmit timeout, possibly after writing a prefix.
 * Valid on the boot CPU with interrupts disabled. Calls must not overlap.
 */
bool early_console_write(const char *message);
void early_console_write_hex(const char *label, uintptr_t value);

#endif

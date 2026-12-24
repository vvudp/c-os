#ifndef COS_EARLY_CONSOLE_H
#define COS_EARLY_CONSOLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Borrow a NUL-terminated string for the duration of the call. Returns false
 * after a transmit timeout, possibly after writing a prefix.
 * Calls serialize the UART with local IRQs masked.
 */
bool early_console_write(const char *message);
/* Transmit raw bytes and return the count sent before any timeout. */
size_t early_console_write_bytes(const void *buffer, size_t length);
void early_console_write_hex(const char *label, uintptr_t value);

#endif

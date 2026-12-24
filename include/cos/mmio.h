#ifndef COS_MMIO_H
#define COS_MMIO_H

#include <stdint.h>

/* Byte transactions on a mapped device register. Architecture supplies I/O ordering. */
uint8_t mmio_read8(const volatile void *address);
void mmio_write8(volatile void *address, uint8_t value);

#endif

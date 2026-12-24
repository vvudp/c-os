#ifndef COS_UART16550_H
#define COS_UART16550_H

#include <cos/device.h>
#include <cos/spinlock.h>

#define UART16550_LSR_TX_READY (1U << 5)
#define UART16550_LSR_RX_READY (1U << 0)

/* The platform owns this port. Hold lock across mapped I/O so remove can
 * clear base and drain existing callers before the core releases the mapping. */
struct uart16550_port {
    struct spinlock lock;
    volatile void *base;
};

/* Byte-wide UART initialized by firmware. Caller serializes raw access. */
uint8_t uart16550_status(const volatile void *base);
bool uart16550_putc(volatile void *base, uint8_t value);
uint8_t uart16550_getc(const volatile void *base);
enum device_result uart16550_probe(struct device *device);
void uart16550_remove(struct device *device);

#endif

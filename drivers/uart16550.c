#include <cos/mmio.h>
#include <cos/uart16550.h>

#define UART_DATA 0U
#define UART_LSR 5U
#define UART_POLL_LIMIT 100000U

uint8_t uart16550_status(const volatile void *base)
{
    return mmio_read8((const volatile uint8_t *)base + UART_LSR);
}

bool uart16550_putc(volatile void *base, uint8_t value)
{
    for (unsigned int attempt = 0; attempt < UART_POLL_LIMIT; ++attempt) {
        if ((uart16550_status(base) & UART16550_LSR_TX_READY) != 0) {
            mmio_write8((volatile uint8_t *)base + UART_DATA, value);
            return true;
        }
    }
    return false;
}

uint8_t uart16550_getc(const volatile void *base)
{
    return mmio_read8((const volatile uint8_t *)base + UART_DATA);
}

enum device_result uart16550_probe(struct device *device)
{
    struct uart16550_port *port = device_platform_data(device);
    const struct resource *regs = device_resource(device, RESOURCE_MMIO, 0);
    if (port == NULL || regs == NULL || regs->length <= UART_LSR) {
        return DEVICE_INVALID;
    }
    volatile void *base = devres_ioremap(device, 0);
    if (base == NULL) {
        return DEVICE_NO_MEMORY;
    }

    bool enabled = spin_lock_irqsave(&port->lock);
    if (port->base != NULL) {
        spin_unlock_irqrestore(&port->lock, enabled);
        return DEVICE_BUSY;
    }
    port->base = base;
    spin_unlock_irqrestore(&port->lock, enabled);
    device_set_drvdata(device, port);
    return DEVICE_OK;
}

void uart16550_remove(struct device *device)
{
    struct uart16550_port *port = device_get_drvdata(device);
    bool enabled = spin_lock_irqsave(&port->lock);
    port->base = NULL;
    spin_unlock_irqrestore(&port->lock, enabled);
}

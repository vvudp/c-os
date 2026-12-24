#include "virt_devices.h"
#include "console.h"

#include <cos/early_console.h>
#include <cos/uart16550.h>
#include <uapi/cos/syscall.h>

static struct uart16550_port port;
static struct device *uart_device;
static struct bus platform_bus = {.name = "qemu-virt", .match = device_match_compatible};
static struct device_class serial_class = {.name = "serial"};
static struct driver console_driver = {
    .name = "uart16550", .compatible = "ns16550a", .bus = &platform_bus,
    .probe = uart16550_probe, .remove = uart16550_remove,
};

bool qemu_virt_console_start(void)
{
    static const struct resource registers = {
        .type = RESOURCE_MMIO, .start = VIRT_UART_BASE, .length = 8,
    };
    const struct device_spec spec = {
        .name = "uart0", .compatible = "ns16550a", .bus = &platform_bus, .class = &serial_class,
        .resources = &registers, .resource_count = 1, .platform_data = &port,
    };
    if (bus_register(&platform_bus) != DEVICE_OK) {
        return false;
    }
    if (device_class_register(&serial_class) != DEVICE_OK) {
        bus_unregister(&platform_bus);
        return false;
    }
    if (driver_register(&console_driver) != DEVICE_OK) {
        device_class_unregister(&serial_class);
        bus_unregister(&platform_bus);
        return false;
    }
    if (device_register(&spec, &uart_device) == DEVICE_OK) {
        bool enabled = spin_lock_irqsave(&port.lock);
        bool bound = port.base != NULL;
        spin_unlock_irqrestore(&port.lock, enabled);
        if (bound) {
            return true;
        }
    }
    qemu_virt_console_stop();
    return false;
}

void qemu_virt_console_stop(void)
{
    if (uart_device != NULL) {
        device_unregister(uart_device);
        device_put(uart_device);
        uart_device = NULL;
    }
    driver_unregister(&console_driver);
    device_class_unregister(&serial_class);
    bus_unregister(&platform_bus);
    tty_reset(&qemu_console_tty);
}

bool early_console_write(const char *message)
{
    volatile void *base = (volatile void *)VIRT_UART_BASE;
    bool enabled = spin_lock_irqsave(&port.lock);
    bool success = true;
    for (; *message != '\0'; ++message) {
        if ((*message == '\n' && !uart16550_putc(base, '\r')) ||
            !uart16550_putc(base, (uint8_t)*message)) {
            success = false;
            break;
        }
    }
    spin_unlock_irqrestore(&port.lock, enabled);
    return success;
}

static size_t write_bytes(volatile void *base, const void *buffer, size_t length)
{
    const uint8_t *bytes = buffer;
    size_t written = 0;
    while (written < length && uart16550_putc(base, bytes[written])) {
        ++written;
    }
    return written;
}

size_t early_console_write_bytes(const void *buffer, size_t length)
{
    bool enabled = spin_lock_irqsave(&port.lock);
    size_t written = write_bytes((volatile void *)VIRT_UART_BASE, buffer, length);
    spin_unlock_irqrestore(&port.lock, enabled);
    return written;
}

static int64_t console_receive(void *context, void *buffer, size_t length)
{
    struct uart16550_port *uart = context;
    uint8_t *out = buffer;
    bool enabled = spin_lock_irqsave(&uart->lock);
    const volatile void *base = uart->base;
    if (base == NULL) {
        spin_unlock_irqrestore(&uart->lock, enabled);
        return -COS_EIO;
    }
    size_t count = 0;
    while (count < length && (uart16550_status(base) & UART16550_LSR_RX_READY) != 0) {
        out[count++] = uart16550_getc(base);
    }
    spin_unlock_irqrestore(&uart->lock, enabled);
    return count != 0 ? (int64_t)count : -COS_EAGAIN;
}

static int64_t console_transmit(void *context, const void *buffer, size_t length)
{
    struct uart16550_port *uart = context;
    bool enabled = spin_lock_irqsave(&uart->lock);
    size_t written = uart->base != NULL ? write_bytes(uart->base, buffer, length) : 0;
    spin_unlock_irqrestore(&uart->lock, enabled);
    return written != 0 ? (int64_t)written : -COS_EIO;
}

static uint16_t console_status(void *context)
{
    struct uart16550_port *uart = context;
    bool enabled = spin_lock_irqsave(&uart->lock);
    if (uart->base == NULL) {
        spin_unlock_irqrestore(&uart->lock, enabled);
        return COS_POLLHUP;
    }
    uint8_t status = uart16550_status(uart->base);
    spin_unlock_irqrestore(&uart->lock, enabled);
    return ((status & UART16550_LSR_RX_READY) != 0 ? COS_POLLIN : 0) |
           ((status & UART16550_LSR_TX_READY) != 0 ? COS_POLLOUT : 0);
}

static const struct tty_transport uart_transport = {
    .receive = console_receive, .transmit = console_transmit, .status = console_status,
};

struct tty qemu_console_tty = {.transport = &uart_transport, .context = &port};

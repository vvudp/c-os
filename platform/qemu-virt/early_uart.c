#include "virt_devices.h"
#include "console.h"

#include <cos/early_console.h>
#include <cos/spinlock.h>
#include <uapi/cos/syscall.h>

#include <stdint.h>

#define UART_TX 0U
#define UART_RX 0U
#define UART_LSR 5U
#define UART_LSR_TX_READY (1U << 5)
#define UART_LSR_RX_READY (1U << 0)
#define UART_POLL_LIMIT 100000U

static struct spinlock uart_lock;

/* The QEMU virt UART has byte-wide registers and is initialized by OpenSBI. */
uint8_t qemu_virt_uart_status(const volatile void *base)
{
    uint8_t value = *((const volatile uint8_t *)base + UART_LSR);

    __asm__ volatile ("fence i, o" ::: "memory");
    return value;
}

static void uart_write(unsigned int reg, uint8_t value)
{
    *(volatile uint8_t *)(VIRT_UART_BASE + reg) = value;
    __asm__ volatile ("fence o, i" ::: "memory");
}

static uint8_t uart_read(unsigned int reg)
{
    uint8_t value = *(const volatile uint8_t *)(VIRT_UART_BASE + reg);
    __asm__ volatile ("fence i, i" ::: "memory");
    return value;
}

static bool uart_putc(uint8_t value)
{
    for (unsigned int attempt = 0; attempt < UART_POLL_LIMIT; ++attempt) {
        if (qemu_virt_uart_status((const volatile void *)VIRT_UART_BASE) & UART_LSR_TX_READY) {
            uart_write(UART_TX, value);
            return true;
        }
    }

    return false;
}

bool early_console_write(const char *message)
{
    bool enabled = spin_lock_irqsave(&uart_lock);
    bool success = true;
    for (; *message != '\0'; ++message) {
        if ((*message == '\n' && !uart_putc('\r')) || !uart_putc((uint8_t)*message)) {
            success = false;
            break;
        }
    }
    spin_unlock_irqrestore(&uart_lock, enabled);
    return success;
}

size_t early_console_write_bytes(const void *buffer, size_t length)
{
    const uint8_t *bytes = buffer;
    bool enabled = spin_lock_irqsave(&uart_lock);
    size_t written = 0;
    while (written < length && uart_putc(bytes[written])) {
        ++written;
    }
    spin_unlock_irqrestore(&uart_lock, enabled);
    return written;
}

static int64_t console_read(void *context, size_t *offset, void *buffer, size_t length)
{
    (void)context;
    (void)offset;
    uint8_t *out = buffer;
    bool enabled = spin_lock_irqsave(&uart_lock);
    size_t count = 0;
    while (count < length &&
           (qemu_virt_uart_status((const volatile void *)VIRT_UART_BASE) & UART_LSR_RX_READY) != 0) {
        out[count++] = uart_read(UART_RX);
    }
    spin_unlock_irqrestore(&uart_lock, enabled);
    return count != 0 ? (int64_t)count : -COS_EAGAIN;
}

static int64_t console_write(void *context, size_t *offset, const void *buffer, size_t length,
                             unsigned int flags)
{
    (void)context;
    (void)offset;
    (void)flags;
    size_t written = early_console_write_bytes(buffer, length);
    return written != 0 ? (int64_t)written : -COS_EIO;
}

static uint16_t console_poll(void *context)
{
    (void)context;
    bool enabled = spin_lock_irqsave(&uart_lock);
    uint8_t status = qemu_virt_uart_status((const volatile void *)VIRT_UART_BASE);
    spin_unlock_irqrestore(&uart_lock, enabled);
    return ((status & UART_LSR_RX_READY) != 0 ? COS_POLLIN : 0) |
           ((status & UART_LSR_TX_READY) != 0 ? COS_POLLOUT : 0);
}

const struct file_ops qemu_console_ops = {
    .read = console_read, .write = console_write, .poll = console_poll,
};

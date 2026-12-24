#include "virt_devices.h"

#include <cos/early_console.h>

#include <stdint.h>

#define UART_TX 0U
#define UART_LSR 5U
#define UART_LSR_TX_READY (1U << 5)
#define UART_POLL_LIMIT 100000U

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
    for (; *message != '\0'; ++message) {
        if (*message == '\n' && !uart_putc('\r')) {
            return false;
        }
        if (!uart_putc((uint8_t)*message)) {
            return false;
        }
    }

    return true;
}

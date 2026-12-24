#ifndef COS_QEMU_VIRT_DEVICES_H
#define COS_QEMU_VIRT_DEVICES_H

#include <stdint.h>

#define VIRT_UART_BASE ((uintptr_t)0x10000000)
#define VIRT_IOREMAP_BASE ((uintptr_t)UINT64_C(0xffffffc100000000))
#define VIRT_IOREMAP_PAGES 4096U
/* QEMU virt TIME increments at 10 MHz. Use a 10 ms scheduling tick. */
#define VIRT_TIMER_HZ UINT64_C(10000000)
#define VIRT_SCHED_INTERVAL (VIRT_TIMER_HZ / 100)

uint8_t qemu_virt_uart_status(const volatile void *base);

#endif

#include <cos/mmio.h>

uint8_t mmio_read8(const volatile void *address)
{
    uint8_t value = *(const volatile uint8_t *)address;
    __asm__ volatile ("fence io, io" ::: "memory");
    return value;
}

void mmio_write8(volatile void *address, uint8_t value)
{
    *(volatile uint8_t *)address = value;
    __asm__ volatile ("fence io, io" ::: "memory");
}

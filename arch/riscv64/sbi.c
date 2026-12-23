#include "sbi.h"

#define SBI_EXT_BASE 0x10UL
#define SBI_EXT_SRST 0x53525354UL
#define SBI_EXT_TIME 0x54494d45UL
#define SBI_BASE_GET_SPEC_VERSION 0UL
#define SBI_BASE_PROBE_EXTENSION 3UL
#define SBI_TIME_SET_TIMER 0UL
#define SBI_SRST_SYSTEM_RESET 0UL
#define SBI_SRST_SHUTDOWN 0UL
#define SBI_SRST_NO_REASON 0UL

struct sbi_result {
    long error;
    unsigned long value;
};

static struct sbi_result sbi_ecall(unsigned long extension, unsigned long function,
                                  unsigned long arg0, unsigned long arg1)
{
    register unsigned long a0 __asm__("a0") = arg0;
    register unsigned long a1 __asm__("a1") = arg1;
    register unsigned long a6 __asm__("a6") = function;
    register unsigned long a7 __asm__("a7") = extension;

    __asm__ volatile ("ecall" : "+r"(a0), "+r"(a1) : "r"(a6), "r"(a7) : "memory");
    return (struct sbi_result){.error = (long)a0, .value = a1};
}

bool riscv_sbi_spec_version(uint32_t *version)
{
    struct sbi_result result = sbi_ecall(SBI_EXT_BASE, SBI_BASE_GET_SPEC_VERSION, 0, 0);

    if (result.error != 0 || result.value > UINT32_MAX) {
        return false;
    }

    *version = (uint32_t)result.value;
    return true;
}

bool riscv_sbi_timer_available(void)
{
    struct sbi_result result = sbi_ecall(SBI_EXT_BASE, SBI_BASE_PROBE_EXTENSION, SBI_EXT_TIME, 0);
    return result.error == 0 && result.value != 0;
}

bool riscv_sbi_timer_set(uint64_t deadline)
{
    return sbi_ecall(SBI_EXT_TIME, SBI_TIME_SET_TIMER, deadline, 0).error == 0;
}

long riscv_sbi_shutdown(void)
{
    return sbi_ecall(SBI_EXT_SRST, SBI_SRST_SYSTEM_RESET,
                     SBI_SRST_SHUTDOWN, SBI_SRST_NO_REASON).error;
}

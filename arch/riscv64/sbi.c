#include "sbi.h"

#define SBI_EXT_BASE 0x10UL
#define SBI_EXT_SRST 0x53525354UL
#define SBI_EXT_TIME 0x54494d45UL
#define SBI_EXT_HSM 0x48534dUL
#define SBI_EXT_IPI 0x735049UL
#define SBI_EXT_RFENCE 0x52464e43UL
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

static struct sbi_result sbi_ecall4(unsigned long extension, unsigned long function,
                                   unsigned long arg0, unsigned long arg1,
                                   unsigned long arg2, unsigned long arg3)
{
    register unsigned long a0 __asm__("a0") = arg0;
    register unsigned long a1 __asm__("a1") = arg1;
    register unsigned long a2 __asm__("a2") = arg2;
    register unsigned long a3 __asm__("a3") = arg3;
    register unsigned long a6 __asm__("a6") = function;
    register unsigned long a7 __asm__("a7") = extension;

    __asm__ volatile ("ecall" : "+r"(a0), "+r"(a1)
                      : "r"(a2), "r"(a3), "r"(a6), "r"(a7) : "memory");
    return (struct sbi_result){.error = (long)a0, .value = a1};
}

static struct sbi_result sbi_ecall(unsigned long extension, unsigned long function,
                                  unsigned long arg0, unsigned long arg1)
{
    return sbi_ecall4(extension, function, arg0, arg1, 0, 0);
}

static bool extension_available(unsigned long extension)
{
    struct sbi_result result = sbi_ecall(SBI_EXT_BASE, SBI_BASE_PROBE_EXTENSION, extension, 0);
    return result.error == 0 && result.value != 0;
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
    return extension_available(SBI_EXT_TIME);
}

bool riscv_sbi_smp_available(void)
{
    return extension_available(SBI_EXT_HSM) && extension_available(SBI_EXT_IPI) &&
           extension_available(SBI_EXT_RFENCE);
}

bool riscv_sbi_hart_start(uintptr_t hart, uintptr_t entry, uintptr_t opaque)
{
    __asm__ volatile ("fence rw, rw" ::: "memory");
    return sbi_ecall4(SBI_EXT_HSM, 0, hart, entry, opaque, 0).error == 0;
}

bool riscv_sbi_send_ipi(uintptr_t hart)
{
    return sbi_ecall(SBI_EXT_IPI, 0, 1, hart).error == 0;
}

bool riscv_sbi_remote_sfence(uintptr_t hart)
{
    __asm__ volatile ("fence rw, rw" ::: "memory");
    return sbi_ecall4(SBI_EXT_RFENCE, 1, 1, hart, 0, 0).error == 0;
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

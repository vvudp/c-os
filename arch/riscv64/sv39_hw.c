#include "sv39_hw.h"

#define SATP_SV39 (UINT64_C(8) << 60)
#define SSTATUS_SUM_MXR ((UINT64_C(1) << 18) | (UINT64_C(1) << 19))

bool riscv_sv39_enable(phys_addr_t root)
{
    uint64_t satp = SATP_SV39 | (root >> 12);
    uint64_t actual;
    uint64_t previous;

    __asm__ volatile ("csrr %[previous], satp\n\t"
                      "sfence.vma zero, zero\n\t"
                      "csrw satp, %[satp]\n\t"
                      "sfence.vma zero, zero\n\t"
                      "csrr %[actual], satp"
                      : [actual] "=r"(actual), [previous] "=&r"(previous)
                      : [satp] "r"(satp)
                      : "memory");
    if (actual != satp) {
        if (actual != previous) {
            __asm__ volatile ("csrw satp, %0\n\tsfence.vma zero, zero"
                              :: "r"(previous) : "memory");
        }
        return false;
    }
    __asm__ volatile ("csrc sstatus, %0" :: "r"(SSTATUS_SUM_MXR) : "memory");
    return true;
}

void riscv_sv39_fence(void)
{
    __asm__ volatile ("sfence.vma zero, zero" ::: "memory");
}

#ifndef COS_USER_RV64_SYSCALL_H
#define COS_USER_RV64_SYSCALL_H

#include <cos/syscall.h>
#include <stdint.h>

static inline long cos_syscall6(long number, uintptr_t first, uintptr_t second, uintptr_t third,
                                uintptr_t fourth, uintptr_t fifth, uintptr_t sixth)
{
    register uintptr_t a0 __asm__("a0") = first;
    register uintptr_t a1 __asm__("a1") = second;
    register uintptr_t a2 __asm__("a2") = third;
    register uintptr_t a3 __asm__("a3") = fourth;
    register uintptr_t a4 __asm__("a4") = fifth;
    register uintptr_t a5 __asm__("a5") = sixth;
    register long a7 __asm__("a7") = number;
    __asm__ volatile ("ecall" : "+r"(a0)
                      : "r"(a1), "r"(a2), "r"(a3), "r"(a4), "r"(a5), "r"(a7) : "memory");
    return (long)a0;
}

static inline long cos_syscall3(long number, uintptr_t first, uintptr_t second, uintptr_t third)
{
    return cos_syscall6(number, first, second, third, 0, 0, 0);
}

#endif

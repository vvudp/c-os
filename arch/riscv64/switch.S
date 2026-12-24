#include "context_offsets.h"

    .text
    .balign 4
    .globl arch_context_switch
    .type arch_context_switch, @function
arch_context_switch:
    /* a0 points to the old context slot. a1 is the incoming saved stack pointer. */
    /* tp belongs to this hart and must not follow a migrated thread. */
    addi sp, sp, -RV_CONTEXT_SIZE
    sd ra, RV_CONTEXT_RA(sp)
    sd s0, RV_CONTEXT_S(0)(sp)
    sd s1, RV_CONTEXT_S(1)(sp)
    sd s2, RV_CONTEXT_S(2)(sp)
    sd s3, RV_CONTEXT_S(3)(sp)
    sd s4, RV_CONTEXT_S(4)(sp)
    sd s5, RV_CONTEXT_S(5)(sp)
    sd s6, RV_CONTEXT_S(6)(sp)
    sd s7, RV_CONTEXT_S(7)(sp)
    sd s8, RV_CONTEXT_S(8)(sp)
    sd s9, RV_CONTEXT_S(9)(sp)
    sd s10, RV_CONTEXT_S(10)(sp)
    sd s11, RV_CONTEXT_S(11)(sp)
    sd sp, 0(a0)

    mv sp, a1
    ld ra, RV_CONTEXT_RA(sp)
    ld s0, RV_CONTEXT_S(0)(sp)
    ld s1, RV_CONTEXT_S(1)(sp)
    ld s2, RV_CONTEXT_S(2)(sp)
    ld s3, RV_CONTEXT_S(3)(sp)
    ld s4, RV_CONTEXT_S(4)(sp)
    ld s5, RV_CONTEXT_S(5)(sp)
    ld s6, RV_CONTEXT_S(6)(sp)
    ld s7, RV_CONTEXT_S(7)(sp)
    ld s8, RV_CONTEXT_S(8)(sp)
    ld s9, RV_CONTEXT_S(9)(sp)
    ld s10, RV_CONTEXT_S(10)(sp)
    ld s11, RV_CONTEXT_S(11)(sp)
    addi sp, sp, RV_CONTEXT_SIZE
    ret
    .size arch_context_switch, . - arch_context_switch

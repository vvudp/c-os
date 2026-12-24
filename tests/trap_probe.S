#include "trap_offsets.h"

    .section .text, "ax", @progbits
    .balign 4
    .globl riscv_test_breakpoint
    .type riscv_test_breakpoint, @function
riscv_test_breakpoint:
    addi sp, sp, -128
    sd ra, 0(sp)
    sd gp, 8(sp)
    sd tp, 16(sp)
    sd s0, 24(sp)
    sd s1, 32(sp)
    sd s2, 40(sp)
    sd s3, 48(sp)
    sd s4, 56(sp)
    sd s5, 64(sp)
    sd s6, 72(sp)
    sd s7, 80(sp)
    sd s8, 88(sp)
    sd s9, 96(sp)
    sd s10, 104(sp)
    sd s11, 112(sp)
    lla t0, riscv_test_saved_sp
    sd sp, 0(t0)

    /* Put a distinct sentinel in every writable GPR except the real stack pointer. */
    li ra, (0x100 + 1)
    li gp, (0x100 + 3)
    li tp, (0x100 + 4)
    li t0, (0x100 + 5)
    li t1, (0x100 + 6)
    li t2, (0x100 + 7)
    li s0, (0x100 + 8)
    li s1, (0x100 + 9)
    li a0, (0x100 + 10)
    li a1, (0x100 + 11)
    li a2, (0x100 + 12)
    li a3, (0x100 + 13)
    li a4, (0x100 + 14)
    li a5, (0x100 + 15)
    li a6, (0x100 + 16)
    li a7, (0x100 + 17)
    li s2, (0x100 + 18)
    li s3, (0x100 + 19)
    li s4, (0x100 + 20)
    li s5, (0x100 + 21)
    li s6, (0x100 + 22)
    li s7, (0x100 + 23)
    li s8, (0x100 + 24)
    li s9, (0x100 + 25)
    li s10, (0x100 + 26)
    li s11, (0x100 + 27)
    li t3, (0x100 + 28)
    li t4, (0x100 + 29)
    li t5, (0x100 + 30)
    li t6, (0x100 + 31)
    .globl riscv_test_breakpoint_pc
riscv_test_breakpoint_pc:
    c.ebreak
    /* Trap again before any code can change the restored registers. */
    .globl riscv_test_breakpoint_next
riscv_test_breakpoint_next:
    c.ebreak
    .globl riscv_test_breakpoint_done
riscv_test_breakpoint_done:
    ld ra, 0(sp)
    ld gp, 8(sp)
    ld tp, 16(sp)
    ld s0, 24(sp)
    ld s1, 32(sp)
    ld s2, 40(sp)
    ld s3, 48(sp)
    ld s4, 56(sp)
    ld s5, 64(sp)
    ld s6, 72(sp)
    ld s7, 80(sp)
    ld s8, 88(sp)
    ld s9, 96(sp)
    ld s10, 104(sp)
    ld s11, 112(sp)
    addi sp, sp, 128
    ret
    .size riscv_test_breakpoint, . - riscv_test_breakpoint

    .globl riscv_test_illegal
    .type riscv_test_illegal, @function
riscv_test_illegal:
    .globl riscv_test_illegal_pc
riscv_test_illegal_pc:
    .2byte 0
    .globl riscv_test_illegal_next
riscv_test_illegal_next:
    ret
    .size riscv_test_illegal, . - riscv_test_illegal

    .globl riscv_test_timer_resume
    .type riscv_test_timer_resume, @function
riscv_test_timer_resume:
    /* Wait for this deadline before accepting a pending indication from SIP. */
.Lwait_deadline:
    rdtime t0
    bltu t0, a0, .Lwait_deadline
.Lwait_pending:
    csrr t0, sip
    andi t0, t0, RV_SIE_STIE
    beqz t0, .Lwait_pending
    li a0, 0
    csrsi sstatus, RV_SSTATUS_SIE
    /* If the IRQ advances sepc by two or four, it misses this increment. */
    .option push
    .option norvc
    addi a0, a0, 1
    .option pop
    /* Wait for the callback before masking IRQs again. Pending is not delivery. */
.Lwait_delivered:
    lw t0, 0(a1)
    bltu t0, a2, .Lwait_delivered
    fence r, rw
    csrr t0, sstatus
    csrci sstatus, RV_SSTATUS_SIE
    andi t0, t0, RV_SSTATUS_SIE
    or a0, a0, t0
    ret
    .size riscv_test_timer_resume, . - riscv_test_timer_resume

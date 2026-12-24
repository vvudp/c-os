#include "trap_offsets.h"
#include "context_offsets.h"

    .section .text, "ax", @progbits
    .balign 4
    .globl riscv_trap_entry
    .type riscv_trap_entry, @function
riscv_trap_entry:
    /* Hardware cleared SIE. Outside a trap, sscratch holds the aligned stack top. */
    csrrw sp, sscratch, sp
    beqz sp, .Lnested_trap
    addi sp, sp, -RV_TF_SIZE

    sd t0, RV_TF_X(5)(sp)
    csrrw t0, sscratch, zero
    sd t0, RV_TF_X(2)(sp)
    sd zero, RV_TF_X(0)(sp)
    sd ra, RV_TF_X(1)(sp)
    sd gp, RV_TF_X(3)(sp)
    sd tp, RV_TF_X(4)(sp)
    sd t1, RV_TF_X(6)(sp)
    sd t2, RV_TF_X(7)(sp)
    sd s0, RV_TF_X(8)(sp)
    sd s1, RV_TF_X(9)(sp)
    sd a0, RV_TF_X(10)(sp)
    sd a1, RV_TF_X(11)(sp)
    sd a2, RV_TF_X(12)(sp)
    sd a3, RV_TF_X(13)(sp)
    sd a4, RV_TF_X(14)(sp)
    sd a5, RV_TF_X(15)(sp)
    sd a6, RV_TF_X(16)(sp)
    sd a7, RV_TF_X(17)(sp)
    sd s2, RV_TF_X(18)(sp)
    sd s3, RV_TF_X(19)(sp)
    sd s4, RV_TF_X(20)(sp)
    sd s5, RV_TF_X(21)(sp)
    sd s6, RV_TF_X(22)(sp)
    sd s7, RV_TF_X(23)(sp)
    sd s8, RV_TF_X(24)(sp)
    sd s9, RV_TF_X(25)(sp)
    sd s10, RV_TF_X(26)(sp)
    sd s11, RV_TF_X(27)(sp)
    sd t3, RV_TF_X(28)(sp)
    sd t4, RV_TF_X(29)(sp)
    sd t5, RV_TF_X(30)(sp)
    sd t6, RV_TF_X(31)(sp)
    /* Both anchors are supervisor data, regardless of the interrupted GPRs. */
    ld tp, RV_TF_SIZE(sp)
    ld gp, RV_TF_SIZE+8(sp)

    csrr t0, sepc
    sd t0, RV_TF_SEPC(sp)
    csrr t0, sstatus
    sd t0, RV_TF_SSTATUS(sp)
    csrr t0, scause
    sd t0, RV_TF_SCAUSE(sp)
    csrr t0, stval
    sd t0, RV_TF_STVAL(sp)

    mv a0, sp
    call riscv_trap_dispatch

    beqz a0, .Lrestore
    andi t0, a0, RV_TRAP_KERNEL_RETURN
    bnez t0, .Lreturn_from_user
    /* Keep the suspended frame on the thread stack and release the trap stack. */
    addi t0, sp, RV_TF_SIZE
    csrw sscratch, t0
    mv sp, a0
    call thread_yield

.Lrestore:
    /* SIE stays clear until sret copies SPIE back into it. */
    ld t0, RV_TF_SEPC(sp)
    csrw sepc, t0
    ld t0, RV_TF_SSTATUS(sp)
    andi t0, t0, ~RV_SSTATUS_SIE
    csrw sstatus, t0

    ld ra, RV_TF_X(1)(sp)
    ld gp, RV_TF_X(3)(sp)
    ld t1, RV_TF_X(6)(sp)
    ld t2, RV_TF_X(7)(sp)
    ld s0, RV_TF_X(8)(sp)
    ld s1, RV_TF_X(9)(sp)
    ld a0, RV_TF_X(10)(sp)
    ld a1, RV_TF_X(11)(sp)
    ld a2, RV_TF_X(12)(sp)
    ld a3, RV_TF_X(13)(sp)
    ld a4, RV_TF_X(14)(sp)
    ld a5, RV_TF_X(15)(sp)
    ld a6, RV_TF_X(16)(sp)
    ld a7, RV_TF_X(17)(sp)
    ld s2, RV_TF_X(18)(sp)
    ld s3, RV_TF_X(19)(sp)
    ld s4, RV_TF_X(20)(sp)
    ld s5, RV_TF_X(21)(sp)
    ld s6, RV_TF_X(22)(sp)
    ld s7, RV_TF_X(23)(sp)
    ld s8, RV_TF_X(24)(sp)
    ld s9, RV_TF_X(25)(sp)
    ld s10, RV_TF_X(26)(sp)
    ld s11, RV_TF_X(27)(sp)
    ld t3, RV_TF_X(28)(sp)
    ld t4, RV_TF_X(29)(sp)
    ld t5, RV_TF_X(30)(sp)
    ld t6, RV_TF_X(31)(sp)

    ld t0, 0(tp)
    csrw sscratch, t0
    ld tp, RV_TF_X(4)(sp)
    ld t0, RV_TF_X(5)(sp)
    ld sp, RV_TF_X(2)(sp)
    sret

.Lreturn_from_user:
    addi t0, sp, RV_TF_SIZE
    csrw sscratch, t0
    andi sp, a0, ~RV_TRAP_KERNEL_RETURN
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

.Lnested_trap:
    /* A synchronous fault in a handler is fatal and must not reuse its stack. */
    csrw sscratch, zero
    wfi
    j .Lnested_trap
    .size riscv_trap_entry, . - riscv_trap_entry

    .balign 4
    .globl riscv_user_enter
    .type riscv_user_enter, @function
riscv_user_enter:
    /* Save a supervisor continuation independently of the user stack pointer. */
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
    sd sp, 0(a1)
    mv sp, a0
    j .Lrestore
    .size riscv_user_enter, . - riscv_user_enter

    .text
    .balign 4
    .globl sched_probe_yield
    .type sched_probe_yield, @function
sched_probe_yield:
    addi sp, sp, -112
    sd s0, 0(sp)
    sd s1, 8(sp)
    sd s2, 16(sp)
    sd s3, 24(sp)
    sd s4, 32(sp)
    sd s5, 40(sp)
    sd s6, 48(sp)
    sd s7, 56(sp)
    sd s8, 64(sp)
    sd s9, 72(sp)
    sd s10, 80(sp)
    sd s11, 88(sp)
    sd ra, 96(sp)
    sd a0, 104(sp)

    /* Check the stack boundary and seed every s-register across a real yield. */
    andi t0, sp, 15
    bnez t0, .Lfailed
    addi s0, a0, 0
    addi s1, a0, 1
    addi s2, a0, 2
    addi s3, a0, 3
    addi s4, a0, 4
    addi s5, a0, 5
    addi s6, a0, 6
    addi s7, a0, 7
    addi s8, a0, 8
    addi s9, a0, 9
    addi s10, a0, 10
    addi s11, a0, 11
    call thread_yield

    ld t0, 104(sp)
    addi t1, t0, 0
    bne s0, t1, .Lfailed
    addi t1, t0, 1
    bne s1, t1, .Lfailed
    addi t1, t0, 2
    bne s2, t1, .Lfailed
    addi t1, t0, 3
    bne s3, t1, .Lfailed
    addi t1, t0, 4
    bne s4, t1, .Lfailed
    addi t1, t0, 5
    bne s5, t1, .Lfailed
    addi t1, t0, 6
    bne s6, t1, .Lfailed
    addi t1, t0, 7
    bne s7, t1, .Lfailed
    addi t1, t0, 8
    bne s8, t1, .Lfailed
    addi t1, t0, 9
    bne s9, t1, .Lfailed
    addi t1, t0, 10
    bne s10, t1, .Lfailed
    addi t1, t0, 11
    bne s11, t1, .Lfailed
    li a0, 1
    j .Ldone
.Lfailed:
    li a0, 0
.Ldone:
    ld ra, 96(sp)
    ld s0, 0(sp)
    ld s1, 8(sp)
    ld s2, 16(sp)
    ld s3, 24(sp)
    ld s4, 32(sp)
    ld s5, 40(sp)
    ld s6, 48(sp)
    ld s7, 56(sp)
    ld s8, 64(sp)
    ld s9, 72(sp)
    ld s10, 80(sp)
    ld s11, 88(sp)
    addi sp, sp, 112
    ret
    .size sched_probe_yield, . - sched_probe_yield

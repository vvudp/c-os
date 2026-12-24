    .section .text.boot, "ax", @progbits
    .balign 4
    .globl _start
    .type _start, @function
_start:
    /* OpenSBI enters in S-mode with a0 = hart ID and a1 = physical DTB address. */
    csrci sstatus, 2
    csrw sie, zero
    lla sp, __boot_stack_top
    lla t0, .Learly_trap
    csrw stvec, t0

    /* The linker aligns both endpoints to 8 bytes. Keep a0 and a1 intact. */
    lla t0, __bss_start
    lla t1, __bss_end
.Lclear_bss:
    bgeu t0, t1, .Lenter_c
    sd zero, 0(t0)
    addi t0, t0, 8
    j .Lclear_bss
.Lenter_c:
    tail riscv_virt_boot
    .size _start, . - _start

    .balign 4
    .globl riscv_secondary_entry
    .type riscv_secondary_entry, @function
riscv_secondary_entry:
    csrci sstatus, 2
    csrw sie, zero
    lla t0, .Ltrap_stop
    csrw stvec, t0
    fence r, rw
    ld sp, 0(a1)
    ld a1, 8(a1)
    tail riscv_virt_secondary
    .size riscv_secondary_entry, . - riscv_secondary_entry

    .balign 4
.Learly_trap:
    /* Fatal direct vector. Start with a fresh boot stack and abandon the old frame. */
    lla t0, .Ltrap_stop
    csrw stvec, t0
    lla sp, __boot_stack_top
    csrr a0, scause
    csrr a1, sepc
    tail riscv_virt_trap

    .balign 4
.Ltrap_stop:
    wfi
    j .Ltrap_stop

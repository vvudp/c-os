#include <cos/syscall.h>

    .section .text.start, "ax", @progbits
    .globl _start
    .type _start, @function
_start:
    ld a0, 0(sp)
    addi a1, sp, 8
    slli a2, a0, 3
    add a2, a2, a1
    addi a2, a2, 8
    call main
    li a7, COS_SYS_EXIT
    ecall
    unimp
    .size _start, . - _start

    .section .note.cos, "a", @note
    .balign 4
    .long 5, 4, COS_ABI_NOTE_TYPE
    .asciz "C-OS"
    .balign 4
    .long COS_ABI_VERSION

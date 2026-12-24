    .section .rodata.user_image, "a", @progbits
    .balign 8
    .globl USER_IMAGE
    .globl USER_IMAGE_END
USER_IMAGE:
    .incbin USER_ELF
USER_IMAGE_END:

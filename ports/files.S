    .section .rodata.tools, "a", @progbits
#define DEV_FILE(name, path, source) \
    .globl name, name##_end ; name: ; .incbin source ; name##_end:
#include "files.inc"

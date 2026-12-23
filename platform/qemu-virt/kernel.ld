OUTPUT_ARCH(riscv)
ENTRY(_start)

PHDRS
{
    text PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
}

SECTIONS
{
    /* QEMU virt DRAM starts at 0x80000000. Keep the first 2 MiB for firmware. */
    . = 0x80200000;
    .text : {
        KEEP(*(.text.boot))
        *(.text .text.*)
    } :text

    .rodata ALIGN(0x1000) : {
        *(.rodata .rodata.* .srodata .srodata.*)
    } :rodata

    /* Keep writable storage on a separate page even when .data is empty. */
    . = ALIGN(0x1000);
    .data : {
        *(.data .data.* .sdata .sdata.*)
    } :data

    .bss ALIGN(8) (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.*)
        *(COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } :data

    .boot_stack ALIGN(16) (NOLOAD) : {
        __boot_stack_bottom = .;
        . += 16K;
        __boot_stack_top = .;
    } :data

    .trap_stack ALIGN(16) (NOLOAD) : {
        . += 16K;
        __trap_stack_top = .;
    } :data

    ASSERT(_start == 0x80200000, "unexpected RV64 kernel entry")
    ASSERT((__boot_stack_top & 15) == 0, "boot stack must be 16-byte aligned")
    ASSERT((__trap_stack_top & 15) == 0, "trap stack must be 16-byte aligned")
}

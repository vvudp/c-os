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
    __kernel_start = .;
    .text : {
        KEEP(*(.text.boot))
        *(.text .text.*)
    } :text

    . = ALIGN(0x1000);
    __rodata_start = .;
    .rodata : {
        *(.rodata .rodata.* .srodata .srodata.*)
    } :rodata

    /* Keep writable storage on a separate page even when .data is empty. */
    . = ALIGN(0x1000);
    __data_start = .;
    .data : {
        *(.data .data.* .sdata .sdata.*)
    } :data

    .bss ALIGN(16) (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.*)
        *(COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } :data

    .boot_guard ALIGN(0x1000) (NOLOAD) : {
        __boot_guard = .;
        . += 0x1000;
    } :data

    .boot_stack (NOLOAD) : {
        __boot_stack_bottom = .;
        . += 16K;
        __boot_stack_top = .;
    } :data

    .trap_guard (NOLOAD) : {
        __trap_guard = .;
        . += 0x1000;
    } :data

    .trap_stack (NOLOAD) : {
        . += 16K;
        __trap_stack_top = .;
    } :data
    __kernel_end = ALIGN(0x1000);

    ASSERT(_start == 0x80200000, "unexpected RV64 kernel entry")
    ASSERT((__boot_stack_top & 15) == 0, "boot stack must be 16-byte aligned")
    ASSERT((__trap_stack_top & 15) == 0, "trap stack must be 16-byte aligned")
    ASSERT((__boot_guard & 0xfff) == 0, "boot guard must be page aligned")
    ASSERT((__trap_guard & 0xfff) == 0, "trap guard must be page aligned")
}

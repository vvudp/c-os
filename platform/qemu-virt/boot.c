#include <cos/early_console.h>
#include <cos/kernel.h>
#include <sbi.h>

#include <stddef.h>
#include <stdint.h>

static void log_hex(const char *label, uintptr_t value)
{
    static const char hex[] = "0123456789abcdef";
    char line[2 + 2 * sizeof(value) + 2] = "0x";

    for (size_t end = sizeof(line) - 2; end > 2; --end) {
        line[end - 1] = hex[value & 0xf];
        value >>= 4;
    }
    line[sizeof(line) - 2] = '\n';

    early_console_write(label);
    early_console_write(line);
}

static _Noreturn void boot_stop(void)
{
    for (;;) {
        __asm__ volatile ("wfi");
    }
}

/* Entered from start.S with the single boot stack and supervisor IRQs disabled. */
_Noreturn void riscv_virt_boot(uintptr_t hart_id, uintptr_t dtb_address)
{
    uint32_t sbi_version;

    if (!kernel_main()) {
        boot_stop();
    }

    /* Firmware owns the DTB storage. This stage only reports its physical address. */
    log_hex("C-OS: hart ID = ", hart_id);
    log_hex("C-OS: DTB = ", dtb_address);
    if (!riscv_sbi_spec_version(&sbi_version)) {
        early_console_write("BOOT:FAIL SBI BASE call failed\n");
        boot_stop();
    }
    log_hex("C-OS: SBI spec version (encoded) = ", sbi_version);

    if (early_console_write("BOOT:PASS\n")) {
#ifdef COS_BOOT_TEST
        log_hex("BOOT:FAIL SBI shutdown returned ", (uintptr_t)riscv_sbi_shutdown());
#endif
    }
    boot_stop();
}

/* Fatal only. The assembly vector discards the interrupted context. */
_Noreturn void riscv_virt_trap(uintptr_t cause, uintptr_t pc)
{
    log_hex("BOOT:FAIL early trap scause = ", cause);
    log_hex("C-OS: sepc = ", pc);
    boot_stop();
}

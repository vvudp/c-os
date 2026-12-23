#include <cos/early_console.h>
#include <cos/irq.h>
#include <cos/kernel.h>
#include <riscv_timer.h>
#include <sbi.h>
#include <trap.h>

#include <stdint.h>

#ifdef COS_BOOT_TEST
bool riscv_run_trap_tests(void);
#endif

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

    riscv_trap_init();
    if (!kernel_main()) {
        boot_stop();
    }

    /* Firmware owns the DTB storage. This stage only reports its physical address. */
    early_console_write_hex("C-OS: hart ID = ", hart_id);
    early_console_write_hex("C-OS: DTB = ", dtb_address);
    if (!riscv_sbi_spec_version(&sbi_version)) {
        early_console_write("BOOT:FAIL SBI BASE call failed\n");
        boot_stop();
    }
    early_console_write_hex("C-OS: SBI spec version (encoded) = ", sbi_version);
    if (!riscv_timer_init()) {
        early_console_write("BOOT:FAIL SBI TIME initialization failed\n");
        boot_stop();
    }

#ifdef COS_BOOT_TEST
    if (!riscv_run_trap_tests()) {
        early_console_write("BOOT:FAIL trap self-test failed\n");
        boot_stop();
    }
#endif
    if (!early_console_write("BOOT:PASS\n")) {
        boot_stop();
    }
#ifdef COS_BOOT_TEST
    early_console_write_hex("BOOT:FAIL SBI shutdown returned ", (uintptr_t)riscv_sbi_shutdown());
#else
    irq_local_restore(true);
#endif
    boot_stop();
}

/* Fatal only. The assembly vector discards the interrupted context. */
_Noreturn void riscv_virt_trap(uintptr_t cause, uintptr_t pc)
{
    early_console_write_hex("BOOT:FAIL early trap scause = ", cause);
    early_console_write_hex("C-OS: sepc = ", pc);
    boot_stop();
}

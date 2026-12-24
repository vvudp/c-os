#include "memory.h"
#include "virt_devices.h"
#include "vm.h"

#include <cos/early_console.h>
#include <cos/ioremap.h>
#include <cos/irq.h>
#include <cos/kernel.h>
#include <cos/memory_stats.h>
#include <cos/page.h>
#include <cos/sched.h>
#include <riscv_timer.h>
#include <sbi.h>
#include <trap.h>

#include <stdint.h>

#ifdef COS_BOOT_TEST
bool riscv_run_trap_tests(void);
bool sched_target_test(void);
bool physical_target_test(const struct boot_memory *memory, const struct boot_allocator *boot);
bool sv39_target_test(struct address_space *space, struct address_space *alternate,
                      phys_addr_t uart, phys_addr_t dtb);
bool memory_services_target_test(struct address_space *space, phys_addr_t uart,
                                 uint8_t (*uart_status)(const volatile void *));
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
    struct boot_memory memory;
    struct boot_allocator boot = {0};

    riscv_trap_init();
    if (!kernel_main()) {
        boot_stop();
    }

    early_console_write_hex("C-OS: hart ID = ", hart_id);
    early_console_write_hex("C-OS: DTB = ", dtb_address);
    if (!qemu_virt_memory_init(dtb_address, &memory, &boot)) {
        early_console_write("BOOT:FAIL physical memory initialization failed\n");
        boot_stop();
    }
    early_console_write_hex("C-OS: free physical pages = ", page_free_count());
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
    if (!physical_target_test(&memory, &boot) || !early_console_write("MEM:PAGES\n")) {
        early_console_write("BOOT:FAIL physical page self-test failed\n");
        boot_stop();
    }
#endif

    struct address_space *space = qemu_virt_vm_init(&memory);
    if (space == NULL) {
        early_console_write("BOOT:FAIL Sv39 initialization failed\n");
        boot_stop();
    }
    early_console_write("C-OS: Sv39 enabled\n");
    if (!kheap_init(qemu_virt_map_ram) ||
        !ioremap_init(space, &memory, VIRT_IOREMAP_BASE, VIRT_IOREMAP_PAGES)) {
        early_console_write("BOOT:FAIL kernel memory services initialization failed\n");
        boot_stop();
    }
    if (!sched_init(hart_id, space, qemu_virt_map_ram)) {
        early_console_write("BOOT:FAIL scheduler initialization failed\n");
        boot_stop();
    }

#ifdef COS_BOOT_TEST
    size_t initial_pages = page_free_count();
    struct address_space alternate = {0};
    if (!qemu_virt_vm_build(&alternate, &memory) ||
        !sv39_target_test(space, &alternate, VIRT_UART_BASE, dtb_address) ||
        !address_space_destroy(&alternate) || page_free_count() != initial_pages ||
        !early_console_write("VM:SV39\n")) {
        early_console_write("BOOT:FAIL Sv39 self-test failed\n");
        boot_stop();
    }
    if (!memory_services_target_test(space, VIRT_UART_BASE, qemu_virt_uart_status) ||
        !early_console_write("MM:SERVICES\n")) {
        early_console_write("BOOT:FAIL kernel memory services self-test failed\n");
        boot_stop();
    }
    if (!riscv_run_trap_tests()) {
        early_console_write("BOOT:FAIL trap self-test failed\n");
        boot_stop();
    }
    if (!sched_target_test() || !early_console_write("SCHED:ROUNDROBIN\n")) {
        early_console_write("BOOT:FAIL scheduler self-test failed\n");
        boot_stop();
    }
#endif
    struct memory_stats usage;
    memory_read_stats(&usage);
    early_console_write_hex("C-OS: managed pages = ", usage.managed_pages);
    early_console_write_hex("C-OS: available pages = ", usage.free_pages);
    early_console_write_hex("C-OS: used pages = ", usage.used_pages);
    early_console_write_hex("C-OS: heap requested bytes = ", (uintptr_t)usage.heap.live_bytes);
    early_console_write_hex("C-OS: mapped MMIO pages = ", usage.io.mapped_pages);
    if (!early_console_write("BOOT:PASS\n")) {
        boot_stop();
    }
#ifdef COS_BOOT_TEST
    early_console_write_hex("BOOT:FAIL SBI shutdown returned ", (uintptr_t)riscv_sbi_shutdown());
    boot_stop();
#else
    irq_local_restore(true);
    for (;;) {
        thread_yield();
        __asm__ volatile ("wfi");
    }
#endif
}

/* Fatal only. The assembly vector discards the interrupted context. */
_Noreturn void riscv_virt_trap(uintptr_t cause, uintptr_t pc)
{
    early_console_write_hex("BOOT:FAIL early trap scause = ", cause);
    early_console_write_hex("C-OS: sepc = ", pc);
    boot_stop();
}

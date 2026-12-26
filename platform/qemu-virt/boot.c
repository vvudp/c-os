#include "memory.h"
#include "console.h"
#include "virt_devices.h"
#include "vm.h"

#include <cos/early_console.h>
#include <cos/uart16550.h>
#include <cos/ioremap.h>
#include <cos/irq.h>
#include <cos/kernel.h>
#include <cos/memory_stats.h>
#include <cos/page.h>
#include <cos/process.h>
#include <cos/sched.h>
#include <cos/timer.h>
#include <riscv_cpu.h>
#include <riscv_timer.h>
#include <sbi.h>
#include <trap.h>

#include <stdint.h>
#include <stdatomic.h>

#define HART_STACK_SIZE (16U * 1024U)

extern char __trap_stack_top[];
extern void riscv_secondary_entry(void);
extern const uint8_t user_init_elf[], user_init_elf_end[];
extern const uint8_t user_echo_elf[], user_echo_elf_end[];
extern const uint8_t user_man_elf[], user_man_elf_end[];
#ifndef COS_BOOT_TEST
extern const uint8_t user_shell_elf[], user_shell_elf_end[];
#endif

struct secondary_start {
    uintptr_t stack;
    uintptr_t index;
};

_Static_assert(offsetof(struct secondary_start, index) == 8, "RV64 HSM entry offset");

static struct secondary_start secondary_start[COS_MAX_CPUS - 1];
static uintptr_t secondary_harts[COS_MAX_CPUS - 1];
static _Alignas(16) unsigned char secondary_stacks[COS_MAX_CPUS - 1][HART_STACK_SIZE];
static _Alignas(16) unsigned char secondary_traps[COS_MAX_CPUS - 1][HART_STACK_SIZE];
static _Atomic(struct address_space *) secondary_space;

#ifdef COS_BOOT_TEST
bool riscv_run_trap_tests(void);
bool sched_target_test(void);
bool sched_preempt_target_test(uint64_t interval);
bool sched_wait_target_test(void);
bool sync_target_test(void);
bool workqueue_target_test(void);
bool smp_target_test(struct address_space *space);
bool user_target_test(const struct process_memory_ops *ops, void *memory);
bool vfs_target_test(void);
bool device_target_test(void);
bool tty_target_test(void);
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

static bool build_process_space(struct address_space *space, void *context)
{
    return qemu_virt_vm_build(space, context);
}

static const struct process_memory_ops process_memory = {
    .build_space = build_process_space, .map_ram = qemu_virt_map_ram, .timer_hz = VIRT_TIMER_HZ,
};

static bool install_file(struct vfs *vfs, const char *path, const uint8_t *image,
                         const uint8_t *end)
{
    struct file *file = NULL;
    if (vfs_open(vfs, path, COS_O_CREAT | COS_O_WRONLY, &file) != 0) {
        return false;
    }
    size_t size = (uintptr_t)end - (uintptr_t)image;
    bool copied = vfs_write(file, image, size) == (int64_t)size;
    vfs_file_put(file);
    return copied;
}

static bool install_userspace(struct vfs *vfs)
{
    if (vfs_mkdir(vfs, "/bin") != 0) {
        return false;
    }
#ifdef COS_DEVELOPMENT
    if (vfs_mkdir(vfs, "/lib") != 0 || vfs_mkdir(vfs, "/include") != 0 ||
        vfs_mkdir(vfs, "/examples") != 0) {
        return false;
    }
#define DEV_FILE(name, path, source) extern const uint8_t name[], name##_end[];
#include "files.inc"
#undef DEV_FILE
#endif
    static const struct {
        const char *path;
        const uint8_t *start;
        const uint8_t *end;
    } files[] = {
        {"/bin/echo", user_echo_elf, user_echo_elf_end},
        {"/bin/man", user_man_elf, user_man_elf_end},
#ifdef COS_DEVELOPMENT
#define DEV_FILE(name, path, source) {path, name, name##_end},
#include "files.inc"
#undef DEV_FILE
#endif
    };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i) {
        if (!install_file(vfs, files[i].path, files[i].start, files[i].end)) {
            return false;
        }
    }
    return true;
}

static bool init_filesystems(void)
{
    struct vfs *vfs = vfs_system();
    if (vfs_mount(vfs, "/", &tmpfs_ops) != 0) {
        return false;
    }
    if (vfs_mkdir(vfs, "/dev") == 0 && vfs_mount(vfs, "/dev", &devfs_ops) == 0) {
        if (vfs_add_device(vfs, "/dev/console", &devfs_ops, &tty_file_ops, &qemu_console_tty) == 0 &&
            vfs_add_device(vfs, "/dev/ttyS0", &devfs_ops, &tty_file_ops, &qemu_console_tty) == 0 &&
            install_userspace(vfs)) {
            return true;
        }
        vfs_unmount(vfs, "/dev");
    }
    vfs_unmount(vfs, "/");
    return false;
}

static _Noreturn void idle_loop(void)
{
    for (;;) {
        irq_local_save();
        if (sched_local_ready()) {
            thread_yield();
        } else {
            /* With SIE clear, a locally enabled IPI stays pending across WFI. */
            __asm__ volatile ("wfi" ::: "memory");
        }
        irq_local_restore(true);
    }
}

_Noreturn void riscv_virt_secondary(uintptr_t hart_id, uintptr_t index)
{
    struct address_space *space = atomic_load_explicit(&secondary_space, memory_order_acquire);
    riscv_cpu_enter((unsigned int)index);
    riscv_trap_init();
    if (!address_space_activate(space) || !sched_attach_cpu(hart_id) || !riscv_timer_init() ||
        !sched_start_preemption(VIRT_SCHED_INTERVAL)) {
        boot_stop();
    }
    riscv_ipi_enable();
    riscv_cpu_online();
    idle_loop();
}

static bool start_secondaries(struct address_space *space, const struct fdt_harts *harts,
                              uintptr_t boot_hart)
{
    size_t count = 0;
    bool found_boot = false;
    for (size_t i = 0; i < harts->count; ++i) {
        uint64_t hart = harts->ids[i];
        if (hart == boot_hart) {
            found_boot = true;
            continue;
        }
        if (hart >= UINTPTR_MAX || count >= COS_MAX_CPUS - 1) {
            return false;
        }
        unsigned int index = (unsigned int)count + 1;
        secondary_harts[count] = (uintptr_t)hart;
        secondary_start[count] = (struct secondary_start){
            (uintptr_t)(secondary_stacks[count] + HART_STACK_SIZE), index,
        };
        riscv_cpu_prepare(index, (uintptr_t)hart, secondary_traps[count] + HART_STACK_SIZE);
        ++count;
    }
    if (!found_boot || (count != 0 && !riscv_sbi_smp_available())) {
        return false;
    }
    atomic_store_explicit(&secondary_space, space, memory_order_release);
    uint64_t start;
    if (!timer_read(&start)) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!riscv_sbi_hart_start(secondary_harts[i], (uintptr_t)riscv_secondary_entry,
                                  (uintptr_t)&secondary_start[i])) {
            return false;
        }
    }
    uint64_t expected = (UINT64_C(1) << (count + 1)) - 1;
    while (cpu_online_mask() != expected) {
        uint64_t now;
        if (!timer_read(&now) || now - start > 100 * VIRT_SCHED_INTERVAL) {
            return false;
        }
    }
    return true;
}

/* Entered from start.S with the single boot stack and supervisor IRQs disabled. */
_Noreturn void riscv_virt_boot(uintptr_t hart_id, uintptr_t dtb_address)
{
    uint32_t sbi_version;
    static struct boot_memory memory;
    struct boot_allocator boot = {0};
    struct fdt_harts harts;

    riscv_cpu_prepare(0, hart_id, __trap_stack_top);
    riscv_cpu_enter(0);
    riscv_trap_init();
    if (!kernel_main()) {
        boot_stop();
    }

    early_console_write_hex("C-OS: hart ID = ", hart_id);
    early_console_write_hex("C-OS: DTB = ", dtb_address);
    if (!qemu_virt_memory_init(dtb_address, &memory, &boot, &harts)) {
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
    riscv_ipi_enable();
    riscv_cpu_online();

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
    if (!memory_services_target_test(space, VIRT_UART_BASE, uart16550_status) ||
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
    if (!sched_start_preemption(VIRT_SCHED_INTERVAL)) {
        early_console_write("BOOT:FAIL scheduler tick initialization failed\n");
        boot_stop();
    }
#ifdef COS_BOOT_TEST
    if (!sched_preempt_target_test(VIRT_SCHED_INTERVAL) || !early_console_write("SCHED:PREEMPT\n")) {
        early_console_write("BOOT:FAIL timer preemption self-test failed\n");
        boot_stop();
    }
    if (!sched_wait_target_test() || !early_console_write("SCHED:WAIT\n")) {
        early_console_write("BOOT:FAIL scheduler wait self-test failed\n");
        boot_stop();
    }
    if (!sync_target_test() || !early_console_write("SCHED:SYNC\n")) {
        early_console_write("BOOT:FAIL synchronization self-test failed\n");
        boot_stop();
    }
    if (!workqueue_target_test() || !early_console_write("SCHED:WORKQUEUE\n")) {
        early_console_write("BOOT:FAIL workqueue self-test failed\n");
        boot_stop();
    }
#endif
    irq_local_restore(true);
#ifdef COS_BOOT_TEST
    if (!tty_target_test() || !early_console_write("DEVICE:TTY\n")) {
        early_console_write("BOOT:FAIL TTY self-test failed\n");
        boot_stop();
    }
    if (!device_target_test() || !early_console_write("DEVICE:PASS\n")) {
        early_console_write("BOOT:FAIL device model self-test failed\n");
        boot_stop();
    }
#endif
    if (!start_secondaries(space, &harts, hart_id)) {
        early_console_write("BOOT:FAIL secondary hart startup failed\n");
        boot_stop();
    }
    early_console_write_hex("C-OS: online harts = ", harts.count);
#ifdef COS_BOOT_TEST
    struct io_stats before_uart;
    struct io_stats bound_uart;
    struct io_stats removed_uart;
    ioremap_read_stats(&before_uart);
    if (!qemu_virt_console_start()) {
        early_console_write("BOOT:FAIL UART probe self-test failed\n");
        boot_stop();
    }
    ioremap_read_stats(&bound_uart);
    qemu_virt_console_stop();
    ioremap_read_stats(&removed_uart);
    if (bound_uart.mappings != before_uart.mappings + 1 ||
        bound_uart.mapped_pages != before_uart.mapped_pages + 1 ||
        removed_uart.mappings != before_uart.mappings ||
        removed_uart.mapped_pages != before_uart.mapped_pages ||
        !early_console_write("DEVICE:UART\n")) {
        early_console_write("BOOT:FAIL UART removal self-test failed\n");
        boot_stop();
    }
#endif
    if (!qemu_virt_console_start()) {
        early_console_write("BOOT:FAIL UART driver initialization failed\n");
        boot_stop();
    }
    if (!init_filesystems()) {
        qemu_virt_console_stop();
        early_console_write("BOOT:FAIL filesystem initialization failed\n");
        boot_stop();
    }
#ifdef COS_BOOT_TEST
    if (harts.count > 1 && (!smp_target_test(space) || !early_console_write("SMP:PASS\n"))) {
        early_console_write("BOOT:FAIL SMP self-test failed\n");
        boot_stop();
    }
    if (!user_target_test(&process_memory, &memory)) {
        early_console_write("BOOT:FAIL user process self-test failed\n");
        boot_stop();
    }
    if (!vfs_target_test() || !early_console_write("VFS:PASS\n")) {
        early_console_write("BOOT:FAIL VFS self-test failed\n");
        boot_stop();
    }
#endif
    struct process_result init;
    size_t init_size = (uintptr_t)user_init_elf_end - (uintptr_t)user_init_elf;
    bool ran_init = process_run(user_init_elf, init_size, "init", &process_memory, &memory, &init);
#ifdef COS_BOOT_TEST
    if (!ran_init || init.faulted || init.status != 0) {
        early_console_write("BOOT:FAIL init user program failed\n");
        boot_stop();
    }
#else
    if (!ran_init) {
        early_console_write("C-OS: could not launch init\n");
    } else if (init.faulted) {
        early_console_write_hex("C-OS: init fault cause = ", init.fault_cause);
    } else if (init.status != 0) {
        early_console_write_hex("C-OS: init exited with status = ", init.status);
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
    if (ran_init && !init.faulted && init.status == 0) {
        struct process_result shell;
        size_t size = (uintptr_t)user_shell_elf_end - (uintptr_t)user_shell_elf;
        if (!process_run(user_shell_elf, size, "shell", &process_memory, &memory, &shell)) {
            early_console_write("C-OS: could not launch shell\n");
        } else if (shell.faulted) {
            early_console_write_hex("C-OS: shell fault cause = ", shell.fault_cause);
        }
    }
    idle_loop();
#endif
}

/* Fatal only. The assembly vector discards the interrupted context. */
_Noreturn void riscv_virt_trap(uintptr_t cause, uintptr_t pc)
{
    early_console_write_hex("BOOT:FAIL early trap scause = ", cause);
    early_console_write_hex("C-OS: sepc = ", pc);
    boot_stop();
}

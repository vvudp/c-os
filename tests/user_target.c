#include <cos/cpu.h>
#include <cos/early_console.h>
#include <cos/heap.h>
#include <cos/irq.h>
#include <cos/memory.h>
#include <cos/process.h>
#include <cos/sched.h>
#include <cos/timer.h>
#include <cos/vfs.h>
#include <trap.h>

#include <stdatomic.h>

extern const uint8_t user_fixture_elf[], user_fixture_elf_end[];

static boot_map_fn backing_map;
static size_t map_budget;

static void *limited_map(phys_addr_t address, size_t size)
{
    if (map_budget == 0) {
        return NULL;
    }
    --map_budget;
    return backing_map(address, size);
}

static bool run_fixture(const struct process_memory_ops *ops, void *memory, const char *name,
                         struct process_result *result)
{
    size_t size = (uintptr_t)user_fixture_elf_end - (uintptr_t)user_fixture_elf;
    return process_run(user_fixture_elf, size, name, ops, memory, result);
}

static bool bad_elf(const struct process_memory_ops *ops, void *memory)
{
    size_t size = (uintptr_t)user_fixture_elf_end - (uintptr_t)user_fixture_elf;
    uint8_t *copy = kmalloc(size);
    if (copy == NULL) {
        return false;
    }
    struct process_result untouched = {.pid = UINT32_MAX};
    memcpy(copy, user_fixture_elf, size);
    copy[18] = 0; /* Wrong machine. */
    bool bad_machine = !process_run(copy, size, "bad", ops, memory, &untouched);
    copy[18] = user_fixture_elf[18];
    copy[48] |= 2; /* A floating-point ABI is unsupported. */
    bool bad_flags = !process_run(copy, size, "bad", ops, memory, &untouched);
    copy[48] = user_fixture_elf[48];
    copy[24] |= 1; /* Odd entry PC within executable code. */
    bool bad_entry = !process_run(copy, size, "bad", ops, memory, &untouched);
    copy[24] = user_fixture_elf[24];
    memset(copy + 32, 0xff, 8); /* Out-of-file program headers. */
    bool bad_offset = !process_run(copy, size, "bad", ops, memory, &untouched);
    bool truncated = !process_run(user_fixture_elf, 63, "bad", ops, memory, &untouched);
    struct process_memory_ops fail = *ops;
    fail.map_ram = limited_map;
    backing_map = ops->map_ram;
    map_budget = 1;
    bool rolled_back = !run_fixture(&fail, memory, "normal", &untouched) && map_budget == 0;
    return kfree(copy) && bad_machine && bad_flags && bad_entry && bad_offset && truncated &&
           rolled_back && untouched.pid == UINT32_MAX;
}

static void peer(void *context)
{
    atomic_store((atomic_bool *)context, true);
}

static void request_reschedule(void *context)
{
    (void)context;
    sched_request_preempt();
}

static bool fixture_case(const struct process_memory_ops *ops, void *memory, const char *name,
                         uint8_t status)
{
    struct process_result result;
    if (!run_fixture(ops, memory, name, &result)) {
        early_console_write(name);
        early_console_write(" could not run\n");
        return false;
    }
    if (result.status != status || result.faulted) {
        early_console_write(name);
        early_console_write_hex(" returned ", result.status);
        early_console_write_hex("C-OS: fault = ", result.fault_cause);
        return false;
    }
    return true;
}

static bool process_features(const struct process_memory_ops *ops, void *memory)
{
    struct vfs *vfs = vfs_system();
    struct file *file = NULL;
    if (vfs_open(vfs, "/exec-probe", COS_O_CREAT | COS_O_WRONLY | COS_O_EXCL, &file) != 0) {
        return false;
    }
    size_t size = (uintptr_t)user_fixture_elf_end - (uintptr_t)user_fixture_elf;
    bool copied = vfs_write(file, user_fixture_elf, size) == (int64_t)size;
    vfs_file_put(file);
    bool passed = copied && fixture_case(ops, memory, "fork", 33) &&
                  fixture_case(ops, memory, "orphan", 37) &&
                  early_console_write("USER:FORK-EXEC-COW\n") && fixture_case(ops, memory, "mmap", 32) &&
                  early_console_write("USER:MMAP\n") && fixture_case(ops, memory, "signal", 34) &&
                  early_console_write("USER:SIGNAL\n") && fixture_case(ops, memory, "hthread", 35) &&
                  fixture_case(ops, memory, "group-exit", 36) &&
                  early_console_write("USER:THREAD\n");
    return vfs_remove(vfs, "/exec-probe", false) == 0 && passed;
}

bool user_target_test(const struct process_memory_ops *ops, void *memory)
{
    const struct address_space *kernel = address_space_current();
    size_t pages = page_free_count();
    struct heap_stats before, after;
    kheap_read_stats(&before);
    struct process_result normal, pointer, kernel_fault, illegal, rerun, filesystem;

    if (!bad_elf(ops, memory) || !run_fixture(ops, memory, "normal", &normal) ||
        normal.faulted || normal.status != 17 || !early_console_write("USER:NORMAL\n") ||
        !run_fixture(ops, memory, "pointer", &pointer) || pointer.faulted ||
        pointer.status != 23 || pointer.pid <= normal.pid || !early_console_write("USER:EFAULT\n") ||
        !run_fixture(ops, memory, "kernel", &kernel_fault) || !kernel_fault.faulted ||
        kernel_fault.fault_cause != RV_EXCEPTION_LOAD_PAGE_FAULT ||
        !early_console_write("USER:ISOLATION\n") ||
        !run_fixture(ops, memory, "illegal", &illegal) || !illegal.faulted ||
        illegal.fault_cause != RV_EXCEPTION_ILLEGAL ||
        !run_fixture(ops, memory, "normal", &rerun) || rerun.faulted || rerun.status != 17 ||
        rerun.pid <= illegal.pid || !early_console_write("USER:RECOVERY\n") ||
        !run_fixture(ops, memory, "vfs", &filesystem) || filesystem.faulted ||
        filesystem.status != 31 || !process_features(ops, memory)) {
        return false;
    }

    atomic_bool ran = false;
    bool enabled = irq_local_save();
    if (!thread_create_on(cpu_index(), peer, &ran)) {
        irq_local_restore(enabled);
        return false;
    }
    uint64_t now;
    bool armed = timer_read(&now) && timer_arm(now, request_reschedule, NULL);
    struct process_result timer;
    bool preempted = armed && run_fixture(ops, memory, "timer", &timer) &&
                     !timer.faulted && timer.status == 29 && atomic_load(&ran);
    bool still_masked = !irq_local_save();
    bool pending = armed && timer_cancel();
    thread_yield();
    irq_local_restore(enabled);
    kheap_read_stats(&after);
    return preempted && still_masked && !pending && address_space_current() == kernel &&
           page_free_count() == pages &&
           before.live_objects == after.live_objects && before.live_bytes == after.live_bytes &&
           before.slab_pages == after.slab_pages && before.large_pages == after.large_pages &&
           early_console_write("USER:PREEMPT\n");
}

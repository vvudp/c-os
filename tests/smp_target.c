#include <cos/cpu.h>
#include <cos/heap.h>
#include <cos/spinlock.h>
#include <cos/sync.h>
#include <trap.h>

#define SMP_VA ((virt_addr_t)UINT64_C(0xffffffc080000000))
#define LOCK_ROUNDS 100U

extern uint64_t sv39_probe_load(uint64_t address);
extern void sv39_probe_store(uint64_t address, uint64_t value);
extern char sv39_probe_load_pc[], sv39_probe_load_resume[];
extern char sv39_probe_store_pc[], sv39_probe_store_resume[];

static bool saw_fault[COS_MAX_CPUS];

struct smp_test {
    struct mutex mutex;
    struct spinlock spin;
    struct completion release;
    struct address_space *space;
    atomic_uint stage;
    atomic_uint reports;
    atomic_bool valid;
    unsigned int mutex_count;
    unsigned int spin_count;
};

struct observer {
    struct smp_test *test;
    unsigned int cpu;
};

enum stage {
    WARM,
    PROTECTED,
    UNMAPPED,
    REMAPPED,
    ABORTED,
};

static bool recover_remote_fault(const struct riscv_trap_frame *frame, uint64_t *resume)
{
    if (frame->stval != SMP_VA) {
        return false;
    }
    if (frame->scause == RV_EXCEPTION_STORE_PAGE_FAULT &&
        frame->sepc == (uintptr_t)sv39_probe_store_pc) {
        *resume = (uintptr_t)sv39_probe_store_resume;
    } else if (frame->scause == RV_EXCEPTION_LOAD_PAGE_FAULT &&
               frame->sepc == (uintptr_t)sv39_probe_load_pc) {
        *resume = (uintptr_t)sv39_probe_load_resume;
    } else {
        return false;
    }
    saw_fault[cpu_index()] = true;
    return true;
}

static bool exercise_locks(struct smp_test *test)
{
    for (unsigned int i = 0; i < LOCK_ROUNDS; ++i) {
        if (!mutex_lock(&test->mutex)) {
            return false;
        }
        ++test->mutex_count;
        if (!mutex_unlock(&test->mutex)) {
            return false;
        }
        bool enabled = spin_lock_irqsave(&test->spin);
        ++test->spin_count;
        spin_unlock_irqrestore(&test->spin, enabled);
        void *object = kmalloc(48);
        if (object == NULL || !kfree(object)) {
            return false;
        }
    }
    return true;
}

static bool wait_for_stage(struct smp_test *test, enum stage stage)
{
    while (atomic_load(&test->stage) < (unsigned int)stage) {
    }
    return atomic_load(&test->stage) == (unsigned int)stage;
}

static void observe_remote_tlb(void *argument)
{
    struct observer *observer = argument;
    struct smp_test *test = observer->test;
    unsigned int cpu = observer->cpu;
    bool enabled = irq_local_save();
    bool load = riscv_exception_register(RV_EXCEPTION_LOAD_PAGE_FAULT, recover_remote_fault);
    bool store = riscv_exception_register(RV_EXCEPTION_STORE_PAGE_FAULT, recover_remote_fault);
    irq_local_restore(enabled);
    bool valid = load && store && cpu_index() == cpu && address_space_current() == test->space &&
                 sv39_probe_load(SMP_VA) == 0x1234 && exercise_locks(test);
    atomic_fetch_add(&test->reports, 1);

    if (wait_for_stage(test, PROTECTED)) {
        saw_fault[cpu] = false;
        sv39_probe_store(SMP_VA, 0x1234);
        valid = valid && saw_fault[cpu];
        atomic_fetch_add(&test->reports, 1);
    }
    if (wait_for_stage(test, UNMAPPED)) {
        saw_fault[cpu] = false;
        sv39_probe_load(SMP_VA);
        valid = valid && saw_fault[cpu];
        atomic_fetch_add(&test->reports, 1);
    }
    if (wait_for_stage(test, REMAPPED)) {
        valid = valid && sv39_probe_load(SMP_VA) == 0x5678;
        atomic_fetch_add(&test->reports, 1);
        bool completed = completion_wait(&test->release);
        valid = valid && completed;
        if (cpu == 1) {
            bool migrated = thread_migrate(0) && cpu_index() == 0;
            bool returned = thread_migrate(cpu) && cpu_index() == cpu;
            valid = valid && migrated && returned;
        }
    }
    enabled = irq_local_save();
    bool removed_load = riscv_exception_unregister(RV_EXCEPTION_LOAD_PAGE_FAULT);
    bool removed_store = riscv_exception_unregister(RV_EXCEPTION_STORE_PAGE_FAULT);
    irq_local_restore(enabled);
    if (!valid || !removed_load || !removed_store) {
        atomic_store(&test->valid, false);
    }
}

static void wait_for_reports(const struct smp_test *test, unsigned int expected)
{
    while (atomic_load(&test->reports) < expected) {
    }
}

static void wait_for_reap(const struct task *task, size_t initial_threads)
{
    for (;;) {
        bool enabled = sched_lock();
        bool reaped = task->thread_count == initial_threads;
        sched_unlock(enabled);
        if (reaped) {
            return;
        }
    }
}

static void record_placement(void *argument)
{
    _Atomic uint64_t *seen = argument;
    atomic_fetch_or(seen, UINT64_C(1) << cpu_index());
}

static bool check_placement(const struct task *task, size_t initial_threads, uint64_t online)
{
    _Atomic uint64_t seen = 0;
    bool created = true;
    for (uint64_t remaining = online; remaining != 0 && created; remaining &= remaining - 1) {
        created = thread_create(record_placement, &seen);
    }
    wait_for_reap(task, initial_threads);
    return created && atomic_load(&seen) == online;
}

static bool check_shootdown(struct smp_test *test, unsigned int count,
                            phys_addr_t first, phys_addr_t second, bool *mapped)
{
    wait_for_reports(test, count);
    if (!address_space_protect(test->space, SMP_VA, VM_READ)) {
        return false;
    }
    atomic_store(&test->stage, PROTECTED);
    wait_for_reports(test, count * 2);
    phys_addr_t removed;
    if (!address_space_unmap(test->space, SMP_VA, &removed)) {
        return false;
    }
    *mapped = false;
    atomic_store(&test->stage, UNMAPPED);
    wait_for_reports(test, count * 3);
    if (removed != first || !address_space_map(test->space, SMP_VA, second, VM_READ)) {
        return false;
    }
    *mapped = true;
    atomic_store(&test->stage, REMAPPED);
    wait_for_reports(test, count * 4);
    return true;
}

bool smp_target_test(struct address_space *space)
{
    const struct task *task = thread_current()->task;
    size_t initial_threads = task->thread_count;
    size_t initial_pages = page_free_count();
    const struct page *first = page_alloc();
    const struct page *second = page_alloc();
    if (first == NULL || second == NULL) {
        if (first != NULL) {
            page_free(page_address(first));
        }
        if (second != NULL) {
            page_free(page_address(second));
        }
        return false;
    }

    phys_addr_t first_pa = page_address(first);
    phys_addr_t second_pa = page_address(second);
    sv39_probe_store(first_pa, 0x1234);
    sv39_probe_store(second_pa, 0x5678);
    bool mapped = address_space_map(space, SMP_VA, first_pa, VM_READ | VM_WRITE);
    struct smp_test test = {.space = space, .valid = true};
    struct observer observers[COS_MAX_CPUS - 1];
    uint64_t online = cpu_online_mask();
    unsigned int count = 0;
    bool owned = mutex_lock(&test.mutex);
    bool created = mapped && owned;
    for (unsigned int cpu = 1; created && cpu < COS_MAX_CPUS; ++cpu) {
        if ((online & (UINT64_C(1) << cpu)) != 0) {
            observers[count] = (struct observer){&test, cpu};
            created = thread_create_on(cpu, observe_remote_tlb, &observers[count]);
            count += created;
        }
    }

    irq_local_restore(true);
    if (created) {
        for (;;) {
            bool enabled = sched_lock();
            unsigned int blocked = 0;
            for (const struct thread *waiter = test.mutex.waiters.head; waiter != NULL;
                 waiter = waiter->wait_next) {
                ++blocked;
            }
            sched_unlock(enabled);
            if (blocked == count) {
                break;
            }
        }
    }
    bool released = owned && mutex_unlock(&test.mutex);
    for (unsigned int i = 0; i < LOCK_ROUNDS; ++i) {
        bool enabled = spin_lock_irqsave(&test.spin);
        ++test.spin_count;
        spin_unlock_irqrestore(&test.spin, enabled);
    }
    bool passed = created && released && count != 0 &&
                  check_shootdown(&test, count, first_pa, second_pa, &mapped);
    if (!passed) {
        atomic_store(&test.stage, ABORTED);
    }
    for (unsigned int i = 0; i < count; ++i) {
        completion_signal(&test.release);
    }
    wait_for_reap(task, initial_threads);
    bool placed = check_placement(task, initial_threads, online);
    irq_local_save();
    bool unmapped = !mapped || address_space_unmap(space, SMP_VA, NULL);
    bool free_first = unmapped && page_free(first_pa);
    bool free_second = unmapped && page_free(second_pa);
    return passed && placed && atomic_load(&test.valid) && test.mutex_count == count * LOCK_ROUNDS &&
           test.spin_count == (count + 1) * LOCK_ROUNDS && free_first && free_second &&
           page_free_count() == initial_pages;
}

#include <cos/irq.h>
#include <cos/cpu.h>
#include <cos/address_space.h>
#include <cos/ioremap.h>
#include <sv39_hw.h>

#include <assert.h>
#include <stdio.h>

#define TABLE_COUNT 8U
#define HIGH_VA UINT64_C(0xffffffc040000000)
#define TEST_PA UINT64_C(0x1234000)
#define NEXT_BRANCH (HIGH_VA + 512 * PAGE_SIZE)
#define IO_TEST_BASE (NEXT_BRANCH - 2 * PAGE_SIZE)
#define IO_TEST_PA UINT64_C(0x10001fff)

static _Alignas(4096) uint64_t tables[TABLE_COUNT][PAGE_SIZE / sizeof(uint64_t)];
static bool used[TABLE_COUNT];
static size_t live;
static unsigned int budget = TABLE_COUNT;
static bool irq_enabled = true;
static unsigned int fences;
static unsigned int fence_needed_before_free;
static unsigned int remote_fences;
static unsigned int remote_needed_before_free;
static unsigned int simulated_cpu;
static unsigned int switches;
static bool switch_allowed = true;

unsigned int cpu_index(void)
{
    return simulated_cpu;
}

void riscv_cpu_flush_remote(uint64_t mask)
{
    assert(!irq_enabled && mask == (UINT64_C(1) << 2));
    ++remote_fences;
}

bool irq_local_save(void)
{
    bool previous = irq_enabled;
    irq_enabled = false;
    return previous;
}

void irq_local_restore(bool enabled)
{
    irq_enabled = enabled;
}

bool riscv_sv39_enable(phys_addr_t root)
{
    assert(root != 0 && !irq_enabled);
    if (!switch_allowed) {
        return false;
    }
    ++switches;
    return true;
}

void riscv_sv39_fence(void)
{
    assert(!irq_enabled);
    ++fences;
}

static bool allocate(phys_addr_t *address)
{
    if (budget == 0) {
        return false;
    }
    --budget;
    for (size_t i = 0; i < TABLE_COUNT; ++i) {
        if (!used[i]) {
            used[i] = true;
            ++live;
            tables[i][0] = UINT64_MAX; /* A recycled table must be cleared. */
            *address = (i + 1) * PAGE_SIZE;
            return true;
        }
    }
    return false;
}

static size_t table_index(phys_addr_t pa)
{
    assert(pa >= PAGE_SIZE && pa <= TABLE_COUNT * PAGE_SIZE && pa % PAGE_SIZE == 0);
    size_t index = (size_t)(pa / PAGE_SIZE - 1);
    assert(used[index]);
    return index;
}

static void *access(phys_addr_t pa)
{
    return tables[table_index(pa)];
}

static void release(phys_addr_t pa)
{
    assert(fences >= fence_needed_before_free);
    assert(remote_fences >= remote_needed_before_free);
    used[table_index(pa)] = false;
    --live;
}

static void test_switches(struct address_space *space, const struct address_space_table_ops *ops)
{
    struct address_space other = {0};
    struct vm_mapping mapping;
    unsigned int initial_fences = fences;
    assert(address_space_current() == space && switches == 1);
    assert(address_space_activate(space) && switches == 1);
    assert(address_space_init(&other, ops) && live == 2);
    assert(address_space_map(&other, HIGH_VA, TEST_PA, VM_READ | VM_WRITE));
    assert(fences == initial_fences && !address_space_lookup(space, HIGH_VA, &mapping));

    switch_allowed = false;
    assert(!address_space_activate(&other) && address_space_current() == space && switches == 1);
    switch_allowed = true;
    assert(address_space_activate(&other) && address_space_current() == &other);
    assert(switches == 2 && !address_space_destroy(&other));
    assert(address_space_protect(&other, HIGH_VA, VM_READ) && fences == initial_fences + 1);

    assert(address_space_activate(space) && switches == 3);
    assert(address_space_unmap(&other, HIGH_VA, NULL) && fences == initial_fences + 1);
    assert(address_space_destroy(&other) && live == 1 && irq_enabled);
}

static void test_remote_flush(struct address_space *space, const struct address_space_table_ops *ops)
{
    struct address_space remote = {0};
    assert(address_space_init(&remote, ops));
    assert(address_space_map(&remote, HIGH_VA, TEST_PA, VM_READ));
    simulated_cpu = 2;
    assert(address_space_current() == NULL && address_space_activate(&remote));
    simulated_cpu = 0;
    unsigned int local = fences;
    assert(address_space_current() == space && !address_space_destroy(&remote));
    assert(address_space_protect(&remote, HIGH_VA, VM_READ | VM_WRITE));
    assert(fences == local && remote_fences == 1);
    struct vm_mapping replacement;
    assert(!address_space_replace(&remote, HIGH_VA + PAGE_SIZE, TEST_PA, VM_READ));
    assert(address_space_replace(&remote, HIGH_VA, TEST_PA + PAGE_SIZE, VM_READ | VM_USER));
    assert(address_space_lookup(&remote, HIGH_VA, &replacement) &&
           replacement.address == TEST_PA + PAGE_SIZE && replacement.permissions == (VM_READ | VM_USER));
    assert(fences == local && remote_fences == 2);
    remote_needed_before_free = remote_fences + 1;
    assert(address_space_unmap(&remote, HIGH_VA, NULL));
    assert(remote_fences == remote_needed_before_free && fences == local);
    simulated_cpu = 2;
    assert(address_space_activate(space));
    simulated_cpu = 0;
    assert(address_space_destroy(&remote) && live == 1);
}

static void test_ioremap(struct address_space *space)
{
    struct boot_memory memory = {
        .ram = {{UINT64_C(0x80000000), UINT64_C(0x80001000)}},
        .ram_count = 1,
    };
    struct io_stats usage;
    struct vm_mapping mapping;
    assert(ioremap_init(space, &memory, IO_TEST_BASE, 12));
    assert(ioremap(UINT64_C(0x7fffffff), 2) == NULL);
    assert(ioremap(IO_TEST_PA, 0) == NULL && ioremap(IO_TEST_PA, SIZE_MAX) == NULL);

    /* The second device page crosses a page-table boundary and needs a new table. */
    budget = 2;
    assert(ioremap(IO_TEST_PA, 2) == NULL && live == 1);
    assert(!address_space_lookup(space, IO_TEST_BASE + PAGE_SIZE, &mapping));
    ioremap_read_stats(&usage);
    assert(usage.mappings == 0 && usage.mapped_pages == 0);

    budget = TABLE_COUNT;
    volatile void *view = ioremap(IO_TEST_PA, 2);
    virt_addr_t va = (uintptr_t)view;
    assert(va == NEXT_BRANCH - 1);
    assert(address_space_lookup(space, va, &mapping) && mapping.address == IO_TEST_PA &&
           mapping.permissions == (VM_READ | VM_WRITE));
    assert(address_space_lookup(space, va + 1, &mapping) && mapping.address == IO_TEST_PA + 1);
    assert(!address_space_lookup(space, IO_TEST_BASE, &mapping));
    assert(!address_space_lookup(space, NEXT_BRANCH + PAGE_SIZE, &mapping));
    ioremap_read_stats(&usage);
    assert(usage.mappings == 1 && usage.mapped_pages == 2);
    assert(!iounmap((const volatile void *)(va + 1)) && iounmap(view) && !iounmap(view));
    assert(live == 1 && !address_space_lookup(space, va, &mapping));

    budget = TABLE_COUNT;
    volatile void *views[4];
    for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); ++i) {
        views[i] = ioremap(IO_TEST_PA, 1);
        assert(views[i] != NULL);
    }
    assert(ioremap(IO_TEST_PA, 1) == NULL);
    assert(iounmap(views[0]) && ioremap(IO_TEST_PA, 1) == views[0]);
    for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); ++i) {
        assert(iounmap(views[i]));
    }
    assert(live == 1);
}

int main(void)
{
    static const struct address_space_table_ops ops = {allocate, access, release};
    struct address_space inactive = {0};
    struct address_space space = {0};
    struct vm_mapping mapping;

    budget = 0;
    assert(!address_space_init(&inactive, &ops) && live == 0 && address_space_current() == NULL);
    budget = TABLE_COUNT;
    assert(address_space_init(&inactive, &ops));
    assert(address_space_map(&inactive, 0, 0, VM_READ));
    assert(live == 3 && address_space_destroy(&inactive) && live == 0);
    budget = TABLE_COUNT;
    assert(address_space_init(&space, &ops) && live == 1);

    budget = 1;
    assert(!address_space_map(&space, HIGH_VA, TEST_PA, VM_READ));
    assert(live == 1 && !address_space_lookup(&space, HIGH_VA, &mapping));
    assert(irq_enabled && fences == 0);

    budget = TABLE_COUNT;
    assert(!address_space_map(&space, UINT64_C(1) << 38, TEST_PA, VM_READ));
    assert(!address_space_map(&space, HIGH_VA + 1, TEST_PA, VM_READ));
    assert(!address_space_map(&space, HIGH_VA, TEST_PA + 1, VM_READ));
    assert(!address_space_map(&space, HIGH_VA, UINT64_C(1) << 56, VM_READ));
    assert(!address_space_map(&space, HIGH_VA, TEST_PA, VM_WRITE));
    assert(!address_space_map(&space, HIGH_VA, TEST_PA, VM_READ | VM_WRITE | VM_EXEC));
    assert(!address_space_map(&space, HIGH_VA, TEST_PA, VM_READ | (1U << 4)));
    assert(live == 1);

    assert(address_space_activate(&space) && !address_space_destroy(&space));
    assert(address_space_map(&space, HIGH_VA, TEST_PA, VM_READ | VM_WRITE));
    assert(live == 3 && fences == 1);
    assert(!address_space_map(&space, HIGH_VA, 0, VM_READ));
    assert(address_space_lookup(&space, HIGH_VA + 17, &mapping));
    assert(mapping.address == TEST_PA + 17 && mapping.permissions == (VM_READ | VM_WRITE));
    assert(address_space_protect(&space, HIGH_VA, VM_READ) && fences == 2);

    assert(address_space_map(&space, HIGH_VA + PAGE_SIZE, 0, VM_READ) && live == 3);
    assert(address_space_map(&space, NEXT_BRANCH, TEST_PA + PAGE_SIZE, VM_READ) && live == 4);
    phys_addr_t old;
    assert(address_space_unmap(&space, HIGH_VA, &old) && old == TEST_PA && live == 4);
    assert(!address_space_unmap(&space, HIGH_VA, &old) && old == TEST_PA);
    assert(!address_space_protect(&space, HIGH_VA, VM_READ));
    assert(address_space_lookup(&space, HIGH_VA + PAGE_SIZE, &mapping) && mapping.address == 0);

    fence_needed_before_free = fences + 1;
    assert(address_space_unmap(&space, HIGH_VA + PAGE_SIZE, NULL) && live == 3);
    assert(fences == fence_needed_before_free);
    assert(address_space_lookup(&space, NEXT_BRANCH, &mapping) && mapping.address == TEST_PA + PAGE_SIZE);
    fence_needed_before_free = fences + 1;
    assert(address_space_unmap(&space, NEXT_BRANCH, NULL) && live == 1);
    assert(fences == fence_needed_before_free);
    assert(address_space_map(&space, HIGH_VA, TEST_PA + PAGE_SIZE, VM_EXEC));
    assert(address_space_lookup(&space, HIGH_VA, &mapping) && mapping.address == TEST_PA + PAGE_SIZE &&
           mapping.permissions == VM_EXEC);
    assert(address_space_unmap(&space, HIGH_VA, NULL) && live == 1 && irq_enabled);

    budget = TABLE_COUNT;
    test_switches(&space, &ops);
    budget = TABLE_COUNT;
    test_remote_flush(&space, &ops);
    test_ioremap(&space);
    puts("Address space, Sv39, TLB and ioremap tests passed");
    return 0;
}

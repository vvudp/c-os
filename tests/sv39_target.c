#include <cos/page.h>
#include <cos/address_space.h>
#include <cos/memory_stats.h>
#include <trap.h>

#define SCRATCH_VA UINT64_C(0xffffffc040000000)

extern char __kernel_start[];
extern char __boot_guard[], __trap_guard[];
extern uint64_t sv39_probe_load(uint64_t address);
extern void sv39_probe_store(uint64_t address, uint64_t value);
extern void sv39_probe_exec(uint64_t address);
extern char sv39_probe_load_pc[], sv39_probe_load_resume[];
extern char sv39_probe_store_pc[], sv39_probe_store_resume[], sv39_probe_exec_resume[];

/* The words contain a valid instruction if execution protection is accidentally absent. */
static const uint64_t rodata_word = UINT64_C(0x00008067);
static uint64_t data_word = UINT64_C(0x00008067);

struct fault_expectation {
    uint64_t cause;
    uint64_t address;
    uintptr_t pc;
    uintptr_t resume;
    bool seen;
};

static struct fault_expectation expected;

static bool recover_fault(const struct riscv_trap_frame *frame, uint64_t *resume_pc)
{
    if (expected.seen || frame->scause != expected.cause || frame->stval != expected.address ||
        frame->sepc != expected.pc) {
        return false;
    }
    expected.seen = true;
    *resume_pc = expected.resume;
    return true;
}

static bool store_faults(uint64_t address, uint64_t value)
{
    expected = (struct fault_expectation){
        RV_EXCEPTION_STORE_PAGE_FAULT, address, (uintptr_t)sv39_probe_store_pc,
        (uintptr_t)sv39_probe_store_resume, false,
    };
    sv39_probe_store(address, value);
    return expected.seen;
}

static bool load_faults(uint64_t address)
{
    expected = (struct fault_expectation){
        RV_EXCEPTION_LOAD_PAGE_FAULT, address, (uintptr_t)sv39_probe_load_pc,
        (uintptr_t)sv39_probe_load_resume, false,
    };
    sv39_probe_load(address);
    return expected.seen;
}

static bool exec_faults(uint64_t address)
{
    expected = (struct fault_expectation){
        RV_EXCEPTION_INSTRUCTION_PAGE_FAULT, address, address,
        (uintptr_t)sv39_probe_exec_resume, false,
    };
    sv39_probe_exec(address);
    return expected.seen;
}

static bool matches_mapping(const struct address_space *space, uint64_t va, phys_addr_t address,
                            unsigned int permissions)
{
    struct vm_mapping mapping;
    return address_space_lookup(space, va, &mapping) && mapping.address == address &&
           mapping.permissions == permissions;
}

static bool test_permissions(const struct address_space *space, phys_addr_t uart,
                             phys_addr_t dtb)
{
    uint64_t text = (uintptr_t)__kernel_start;
    uint64_t rodata = (uintptr_t)&rodata_word;
    uint64_t data = (uintptr_t)&data_word;
    struct vm_mapping unused;

    return matches_mapping(space, text, text, VM_READ | VM_EXEC) &&
           matches_mapping(space, rodata, rodata, VM_READ) &&
           matches_mapping(space, data, data, VM_READ | VM_WRITE) &&
           matches_mapping(space, uart, uart, VM_READ | VM_WRITE) &&
           !address_space_lookup(space, dtb, &unused) &&
           store_faults(text, sv39_probe_load(text)) && store_faults(rodata, rodata_word) &&
           exec_faults(rodata) && exec_faults(data);
}

static bool test_remap(struct address_space *space)
{
    size_t initial = page_free_count();
    const struct page *first = page_alloc();
    const struct page *second = page_alloc();
    if (first == NULL || second == NULL) {
        return false;
    }
    phys_addr_t pa = page_address(first);
    phys_addr_t replacement = page_address(second);
    sv39_probe_store(pa, 0x1234);
    sv39_probe_store(replacement, 0x5678);

    if (!address_space_map(space, SCRATCH_VA, pa, VM_READ | VM_WRITE) ||
        address_space_map(space, SCRATCH_VA, replacement, VM_READ) ||
        sv39_probe_load(SCRATCH_VA) != 0x1234 ||
        !address_space_protect(space, SCRATCH_VA, VM_READ) ||
        !store_faults(SCRATCH_VA, 1) || sv39_probe_load(SCRATCH_VA) != 0x1234 ||
        !address_space_protect(space, SCRATCH_VA, VM_READ | VM_WRITE)) {
        return false;
    }

    sv39_probe_store(SCRATCH_VA, 0x4321);
    phys_addr_t removed;
    return sv39_probe_load(pa) == 0x4321 &&
           address_space_unmap(space, SCRATCH_VA, &removed) && removed == pa &&
           load_faults(SCRATCH_VA) &&
           address_space_map(space, SCRATCH_VA, replacement, VM_READ) &&
           sv39_probe_load(SCRATCH_VA) == 0x5678 &&
           address_space_unmap(space, SCRATCH_VA, NULL) &&
           page_free(pa) && page_free(replacement) && page_free_count() == initial;
}

static bool test_switch(struct address_space *space, struct address_space *alternate)
{
    const struct page *first = page_alloc();
    const struct page *second = page_alloc();
    if (first == NULL || second == NULL) {
        return false;
    }
    phys_addr_t pa = page_address(first);
    phys_addr_t other = page_address(second);
    sv39_probe_store(pa, 0x1122);
    sv39_probe_store(other, 0x3344);

    /* Populate the same virtual translation under both roots using the same hardware ASID. */
    if (address_space_current() != space ||
        !address_space_map(space, SCRATCH_VA, pa, VM_READ | VM_WRITE) ||
        !address_space_map(alternate, SCRATCH_VA, other, VM_READ) ||
        sv39_probe_load(SCRATCH_VA) != 0x1122 ||
        !address_space_activate(alternate) || address_space_current() != alternate ||
        sv39_probe_load(SCRATCH_VA) != 0x3344 || !store_faults(SCRATCH_VA, 1) ||
        address_space_destroy(alternate)) {
        return false;
    }

    /* Changing the inactive space must not change the current translation. */
    if (!address_space_protect(space, SCRATCH_VA, VM_READ) ||
        sv39_probe_load(SCRATCH_VA) != 0x3344 ||
        !address_space_activate(space) || sv39_probe_load(SCRATCH_VA) != 0x1122 ||
        !store_faults(SCRATCH_VA, 1)) {
        return false;
    }

    phys_addr_t removed;
    struct vm_mapping unmapped;
    return address_space_unmap(alternate, SCRATCH_VA, &removed) && removed == other &&
           sv39_probe_load(SCRATCH_VA) == 0x1122 &&
           !address_space_lookup(alternate, SCRATCH_VA, &unmapped) &&
           address_space_activate(alternate) && load_faults(SCRATCH_VA) &&
           address_space_activate(space) && address_space_current() == space &&
           address_space_unmap(space, SCRATCH_VA, &removed) && removed == pa &&
           page_free(other) && page_free(pa);
}

bool sv39_target_test(struct address_space *space, struct address_space *alternate,
                      phys_addr_t uart, phys_addr_t dtb)
{
    return riscv_exception_register(RV_EXCEPTION_INSTRUCTION_PAGE_FAULT, recover_fault) &&
           riscv_exception_register(RV_EXCEPTION_LOAD_PAGE_FAULT, recover_fault) &&
           riscv_exception_register(RV_EXCEPTION_STORE_PAGE_FAULT, recover_fault) &&
           test_permissions(space, uart, dtb) && test_remap(space) &&
           test_switch(space, alternate) &&
           riscv_exception_unregister(RV_EXCEPTION_INSTRUCTION_PAGE_FAULT) &&
           riscv_exception_unregister(RV_EXCEPTION_LOAD_PAGE_FAULT) &&
           riscv_exception_unregister(RV_EXCEPTION_STORE_PAGE_FAULT);
}

static bool test_heap(void)
{
    struct memory_stats before, during, after;
    memory_read_stats(&before);
    unsigned char *a = kmalloc(13);
    unsigned char *b = kmalloc(31);
    unsigned char *large = kmalloc(5000);
    if (a == NULL || b == NULL || large == NULL || kmalloc(0) != NULL) {
        return false;
    }
    memory_read_stats(&during);
    a[12] = 0x12;
    b[30] = 0x34;
    large[4999] = 0x56;

    if (during.heap.live_objects != before.heap.live_objects + 3 ||
        during.heap.live_bytes != before.heap.live_bytes + 5044 ||
        during.heap.slab_pages != before.heap.slab_pages + 2 ||
        during.heap.large_pages != before.heap.large_pages + 2 ||
        during.used_pages != before.used_pages + 4 ||
        a[12] != 0x12 || b[30] != 0x34 || large[4999] != 0x56 ||
        kfree(b + 1) || !kfree(a) || !kfree(b) || !kfree(large)) {
        return false;
    }

    memory_read_stats(&after);
    return after.free_pages == before.free_pages && after.heap.live_bytes == before.heap.live_bytes &&
           after.heap.live_objects == before.heap.live_objects &&
           after.heap.slab_pages == before.heap.slab_pages &&
           after.heap.large_pages == before.heap.large_pages;
}

static bool test_io_guards(struct address_space *space, phys_addr_t uart,
                           uint8_t (*uart_status)(const volatile void *))
{
    struct memory_stats before, during, after;
    memory_read_stats(&before);
    volatile void *mapping = ioremap(uart, PAGE_SIZE);
    if (mapping == NULL) {
        return false;
    }
    uint64_t va = (uintptr_t)mapping;
    memory_read_stats(&during);

    if (during.io.mappings != before.io.mappings + 1 ||
        during.io.mapped_pages != before.io.mapped_pages + 1 ||
        !matches_mapping(space, va, uart, VM_READ | VM_WRITE) ||
        (uart_status(mapping) & 0x60) !=
            (uart_status((const volatile void *)(uintptr_t)uart) & 0x60) ||
        !load_faults(va - PAGE_SIZE) || !load_faults(va + PAGE_SIZE) ||
        !iounmap(mapping) || iounmap(mapping) || !load_faults(va)) {
        return false;
    }

    memory_read_stats(&after);
    return after.io.mappings == before.io.mappings && after.io.mapped_pages == before.io.mapped_pages &&
           after.free_pages == before.free_pages;
}

bool memory_services_target_test(struct address_space *space, phys_addr_t uart,
                                 uint8_t (*uart_status)(const volatile void *))
{
    return test_heap() &&
           riscv_exception_register(RV_EXCEPTION_LOAD_PAGE_FAULT, recover_fault) &&
           load_faults((uintptr_t)__boot_guard) && load_faults((uintptr_t)__trap_guard) &&
           test_io_guards(space, uart, uart_status) &&
           riscv_exception_unregister(RV_EXCEPTION_LOAD_PAGE_FAULT);
}

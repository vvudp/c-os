#include <cos/heap.h>
#include <cos/irq.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#define RAM_BASE UINT64_C(0x10000000)
#define RAM_PAGES 32U

static unsigned char *ram;
static bool irq_enabled;
static bool map_available = true;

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

static void *map_ram(phys_addr_t address, size_t bytes)
{
    assert(address >= RAM_BASE && address - RAM_BASE < RAM_PAGES * PAGE_SIZE);
    size_t offset = (size_t)(address - RAM_BASE);
    assert(bytes <= RAM_PAGES * PAGE_SIZE - offset);
    return map_available ? ram + offset : NULL;
}

static void test_slabs(void)
{
    size_t initial = page_free_count();
    unsigned char *pointers[140];
    struct heap_stats usage;

    for (size_t i = 0; i < sizeof(pointers) / sizeof(pointers[0]); ++i) {
        pointers[i] = kmalloc(13);
        assert(pointers[i] != NULL && (uintptr_t)pointers[i] % _Alignof(max_align_t) == 0);
        pointers[i][12] = (unsigned char)i;
    }
    kheap_read_stats(&usage);
    assert(usage.slab_pages == 2 && usage.live_objects == 140 && usage.live_bytes == 140 * 13);
    assert(page_free_count() == initial - 2 && irq_enabled);
    for (size_t i = 0; i < sizeof(pointers) / sizeof(pointers[0]); ++i) {
        assert(pointers[i][12] == (unsigned char)i);
    }

    assert(!kfree(pointers[139] + 1));
    assert(kfree(pointers[139]) && !kfree(pointers[139]));
    void *reused = kmalloc(7);
    assert(reused == pointers[139] && kfree(reused));
    for (size_t i = 0; i < 139; ++i) {
        assert(kfree(pointers[i]));
    }
    assert(!kfree(pointers[139]) && page_free_count() == initial);
}

static void test_large_and_failures(void)
{
    size_t initial = page_free_count();
    struct heap_stats usage;
    map_available = false;
    assert(kmalloc(8) == NULL && kmalloc(13000) == NULL && page_free_count() == initial);
    map_available = true;

    unsigned char *large = kmalloc(13000);
    assert(large != NULL && (uintptr_t)large % _Alignof(max_align_t) == 0);
    large[12999] = 0x23;
    kheap_read_stats(&usage);
    assert(usage.large_pages == 4 && usage.live_bytes == 13000 && usage.live_objects == 1);
    assert(large[12999] == 0x23 && !kfree(large + 1));
    assert(!kfree(&initial) && kfree(large) && !kfree(large));

    void *held[RAM_PAGES];
    size_t count = 0;
    for (; count < RAM_PAGES && (held[count] = kmalloc(3000)) != NULL; ++count) {
    }
    assert(count == initial && kmalloc(1) == NULL && kmalloc(SIZE_MAX) == NULL);
    while (count != 0) {
        assert(kfree(held[--count]));
    }
    kheap_read_stats(&usage);
    assert(usage.live_objects == 0 && usage.slab_pages == 0 && usage.large_pages == 0 &&
           usage.live_bytes == 0 && page_free_count() == initial && irq_enabled);
}

int main(void)
{
    assert(kmalloc(1) == NULL && kfree(NULL));
    ram = aligned_alloc(PAGE_SIZE, RAM_PAGES * PAGE_SIZE);
    assert(ram != NULL);
    struct boot_memory memory = {0};
    struct boot_allocator boot = {0};
    assert(boot_memory_add_ram(&memory, RAM_BASE, RAM_PAGES * PAGE_SIZE));
    assert(boot_allocator_init(&boot, &memory));
    assert(page_allocator_init(&boot, map_ram));
    assert(kheap_init(map_ram) && !kheap_init(map_ram));
    irq_enabled = true;

    test_slabs();
    test_large_and_failures();
    free(ram);
    puts("Slab, kmalloc, kfree and heap statistics tests passed");
    return 0;
}

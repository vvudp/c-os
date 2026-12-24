#include <cos/irq.h>
#include <cos/page.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#define BLOCK_BASE UINT64_C(0x10000)
#define SPARSE_BASE UINT64_C(0x30000)
#define BLOCK_PAGES 16
#define POOL_PAGES 22

static bool interrupts_enabled;
static void *metadata;

bool irq_local_save(void)
{
    bool enabled = interrupts_enabled;
    interrupts_enabled = false;
    return enabled;
}

void irq_local_restore(bool enabled)
{
    interrupts_enabled = enabled;
}

static void *map_metadata(phys_addr_t address, size_t bytes)
{
    assert(address == PAGE_SIZE && bytes <= PAGE_SIZE);
    metadata = malloc(bytes);
    assert(metadata != NULL);
    return metadata;
}

static phys_addr_t alloc_block(unsigned int order)
{
    const struct page *page = page_alloc_order(order);
    assert(page != NULL);
    phys_addr_t address = page_address(page);
    assert(address % (PAGE_SIZE << order) == 0);
    return address;
}

static void test_split_and_coalesce(void)
{
    assert(page_alloc_order(PAGE_MAX_ORDER + 1) == NULL);
    assert(!page_free_order(BLOCK_BASE, PAGE_MAX_ORDER + 1));
    assert(page_alloc_order(5) == NULL && page_free_count() == POOL_PAGES);
    interrupts_enabled = true;

    phys_addr_t low = alloc_block(3);
    phys_addr_t high = alloc_block(3);
    assert(low == BLOCK_BASE && high == BLOCK_BASE + 8 * PAGE_SIZE);
    assert(page_free_count() == POOL_PAGES - BLOCK_PAGES);
    assert(page_alloc_order(2) == NULL); /* Six pages remain across a hole. */
    assert(!page_free(BLOCK_BASE) && !page_free_order(BLOCK_BASE, 2));
    assert(!page_free_order(BLOCK_BASE + 4 * PAGE_SIZE, 2));
    assert(!page_free_order(BLOCK_BASE + 1, 3));
    assert(!page_free(SPARSE_BASE + 3 * PAGE_SIZE));

    /* Releasing the higher block last must move the merged head down. */
    assert(page_free_order(low, 3));
    assert(page_alloc_order(4) == NULL);
    assert(page_free_order(high, 3));
    assert(!page_free_order(high, 3));
    assert(alloc_block(4) == BLOCK_BASE);
    assert(page_free_order(BLOCK_BASE, 4));
    assert(interrupts_enabled && page_free_count() == POOL_PAGES);
}

static void test_fragmentation(void)
{
    phys_addr_t addresses[POOL_PAGES];
    for (size_t i = 0; i < POOL_PAGES; ++i) {
        addresses[i] = alloc_block(0);
        for (size_t j = 0; j < i; ++j) {
            assert(addresses[i] != addresses[j]);
        }
    }
    assert(page_alloc() == NULL && page_free_count() == 0);

    /* Keep every odd page and both sparse extents allocated. */
    for (size_t i = 0; i < BLOCK_PAGES; i += 2) {
        assert(page_free(BLOCK_BASE + i * PAGE_SIZE));
    }
    assert(page_free_count() == 8 && page_alloc_order(1) == NULL);

    assert(page_free(BLOCK_BASE + PAGE_SIZE));
    assert(alloc_block(1) == BLOCK_BASE);
    assert(page_free_order(BLOCK_BASE, 1));
    for (size_t i = 3; i < BLOCK_PAGES; i += 2) {
        assert(page_free(BLOCK_BASE + i * PAGE_SIZE));
    }
    assert(alloc_block(4) == BLOCK_BASE);
    assert(page_free_order(BLOCK_BASE, 4));

    for (size_t i = 0; i < POOL_PAGES; ++i) {
        if (addresses[i] >= SPARSE_BASE) {
            assert(page_free(addresses[i]));
        }
    }
    assert(page_free_count() == POOL_PAGES);
    assert(alloc_block(4) == BLOCK_BASE);
    /* A high-order request must still fail when only the sparse extents remain. */
    assert(page_alloc_order(2) == NULL);
    assert(page_free_order(BLOCK_BASE, 4));
}

int main(void)
{
    struct boot_memory memory = {0};
    struct boot_allocator boot = {0};
    assert(boot_memory_add_ram(&memory, PAGE_SIZE, PAGE_SIZE));
    assert(boot_memory_add_ram(&memory, BLOCK_BASE, BLOCK_PAGES * PAGE_SIZE));
    assert(boot_memory_add_ram(&memory, SPARSE_BASE, BLOCK_PAGES * PAGE_SIZE));
    assert(boot_memory_reserve(&memory, SPARSE_BASE + 3 * PAGE_SIZE, 10 * PAGE_SIZE));
    assert(boot_allocator_init(&boot, &memory));
    assert(page_allocator_init(&boot, map_metadata) && page_free_count() == POOL_PAGES);

    test_split_and_coalesce();
    test_fragmentation();
    free(metadata);
    puts("Buddy split, coalescing and fragmentation tests passed");
    return 0;
}

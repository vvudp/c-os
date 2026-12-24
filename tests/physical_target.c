#include <cos/page.h>

static bool in_free_span(const struct boot_allocator *boot, phys_addr_t address, uint64_t size)
{
    for (size_t i = 0; i < boot->count; ++i) {
        struct phys_range span = boot->free[i];
        if (address >= span.start && address < span.end && size <= span.end - address) {
            return true;
        }
    }
    return false;
}

/* Exercise the whole live QEMU pool before the ordinary trap regression. */
bool physical_target_test(const struct boot_memory *memory, const struct boot_allocator *boot)
{
    if (!boot->sealed || page_free_count() == 0) {
        return false;
    }

    size_t initial = page_free_count();
    const struct page *block = page_alloc_order(2);
    if (block == NULL) {
        return false;
    }
    phys_addr_t base = page_address(block);
    if (base % (4 * PAGE_SIZE) != 0 || !in_free_span(boot, base, 4 * PAGE_SIZE) ||
        page_free_count() != initial - 4 || page_free(base) ||
        !page_free_order(base, 2) || page_free_count() != initial) {
        return false;
    }

    for (size_t i = 0; i < initial; ++i) {
        const struct page *page = page_alloc();
        if (page == NULL) {
            return false;
        }
        phys_addr_t address = page_address(page);
        if (address % PAGE_SIZE != 0 || !in_free_span(boot, address, PAGE_SIZE)) {
            return false;
        }
        for (size_t j = 0; j < memory->reserved_count; ++j) {
            struct phys_range reserved = memory->reserved[j];
            if (address < reserved.end && reserved.start < address + PAGE_SIZE) {
                return false;
            }
        }
    }

    if (page_alloc() != NULL || page_free_count() != 0 ||
        page_free(memory->ram[0].start) || page_free(1)) {
        return false;
    }

    for (size_t i = 0; i < boot->count; ++i) {
        struct phys_range span = boot->free[i];
        for (phys_addr_t address = span.start; address < span.end; address += PAGE_SIZE) {
            if (!page_free(address) || page_free(address)) {
                return false;
            }
        }
    }

    const struct page *page = page_alloc();
    return page != NULL && page_free(page_address(page)) && page_free_count() == initial;
}

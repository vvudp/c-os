#include <cos/fdt.h>
#include <cos/irq.h>
#include <cos/page.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static void *reject_mapping(phys_addr_t address, size_t bytes)
{
    (void)address;
    (void)bytes;
    return NULL;
}

static void *map_metadata(phys_addr_t address, size_t bytes)
{
    assert(address == UINT64_C(0x80004000) && bytes != 0 && bytes <= PAGE_SIZE);
    metadata = malloc(bytes);
    assert(metadata != NULL);
    return metadata;
}

static int compare_addresses(const void *left, const void *right)
{
    phys_addr_t a = *(const phys_addr_t *)left;
    phys_addr_t b = *(const phys_addr_t *)right;
    return (a > b) - (a < b);
}

static uint32_t read_be32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void test_fdt(const char *path, struct boot_memory *memory)
{
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    unsigned char data[4096];
    size_t size = fread(data, 1, sizeof(data), file);
    assert(feof(file) && !ferror(file) && fclose(file) == 0);

    size_t parsed_size;
    assert(fdt_read_memory(data, size, memory, &parsed_size) && parsed_size == size);
    struct fdt_harts harts;
    assert(fdt_read_boot(data, size, memory, &parsed_size, &harts));
    assert(harts.count == 2 && harts.ids[0] == 1 && harts.ids[1] == UINT64_C(0x100000003));
    assert(memory->ram_count == 2 && memory->ram[0].start == UINT64_C(0x80000003));
    assert(memory->ram[0].end == UINT64_C(0x80010000));
    assert(memory->ram[1].start == UINT64_C(0x100002000));
    assert(memory->reserved_count == 4);
    assert(memory->reserved[0].start == UINT64_C(0x800030ff));
    assert(memory->reserved[2].start == UINT64_C(0x8000a001));

    for (size_t n = 0; n < size; ++n) {
        assert(!fdt_read_memory(data, n, memory, &parsed_size));
    }

    unsigned char invalid[sizeof(data)];
    memcpy(invalid, data, size);
    invalid[8] = 0xff; /* Structure offset outside the blob. */
    assert(!fdt_read_memory(invalid, size, memory, &parsed_size));

    memcpy(invalid, data, size);
    size_t reservation = read_be32(data + 16);
    memset(invalid + reservation, 0xff, 8); /* address + length wraps. */
    assert(!fdt_read_memory(invalid, size, memory, &parsed_size));

    memcpy(invalid, data, size);
    size_t structure = read_be32(data + 8);
    size_t structure_size = read_be32(data + 36);
    invalid[structure + structure_size - 1] = 0xff; /* Missing FDT_END token. */
    assert(!fdt_read_memory(invalid, size, memory, &parsed_size));
    assert(parsed_size == size && memory->ram_count == 2 && memory->reserved_count == 4);
}

static void test_boot_allocator(struct boot_memory *memory, struct boot_allocator *boot)
{
    assert(boot_memory_add_ram(memory, UINT64_C(0x80002000), PAGE_SIZE));
    assert(boot_memory_reserve(memory, UINT64_C(0x80007080), 4));
    assert(!boot_memory_reserve(memory, UINT64_MAX, 1));
    assert(memory->ram_count == 2 && memory->reserved_count == 4);

    assert(boot_allocator_init(boot, memory) && boot->count == 6);
    assert(!boot_allocator_init(boot, memory));
    assert(boot->free[0].start == UINT64_C(0x80001000));
    assert(boot->free[0].end == UINT64_C(0x80003000));
    assert(boot->free[1].start == UINT64_C(0x80004000));
    assert(boot->free[2].start == UINT64_C(0x80009000));
    assert(boot->free[3].start == UINT64_C(0x8000b000));
    assert(boot->free[4].start == UINT64_C(0x100002000));

    phys_addr_t physical = 0;
    assert(!boot_alloc(boot, PAGE_SIZE, 3, &physical) && physical == 0);
    assert(!boot_alloc(boot, SIZE_MAX, PAGE_SIZE, &physical) && physical == 0);
    assert(!boot_alloc(boot, 6 * PAGE_SIZE, PAGE_SIZE, &physical) && physical == 0);
    assert(boot_alloc(boot, 1, 2 * PAGE_SIZE, &physical) && physical == UINT64_C(0x80002000));
}

static void test_page_allocator(const struct boot_memory *memory, struct boot_allocator *boot)
{
    assert(page_alloc() == NULL && !page_free(UINT64_C(0x80005000)));
    struct boot_memory tiny_memory = {0};
    struct boot_allocator tiny = {0};
    assert(boot_memory_add_ram(&tiny_memory, PAGE_SIZE, PAGE_SIZE));
    assert(boot_allocator_init(&tiny, &tiny_memory));
    assert(!page_allocator_init(&tiny, map_metadata) && !tiny.sealed);
    assert(tiny.free[0].start == PAGE_SIZE);
    assert(!page_allocator_init(boot, reject_mapping) && !boot->sealed);
    assert(page_allocator_init(boot, map_metadata) && boot->sealed);
    assert(!page_allocator_init(boot, map_metadata));
    assert(!boot_allocator_init(boot, memory));

    phys_addr_t addresses[11];
    size_t count = sizeof(addresses) / sizeof(addresses[0]);
    assert(!boot_alloc(boot, 1, PAGE_SIZE, &addresses[0]));
    assert(page_free_count() == count);
    assert(!page_free(UINT64_C(0x80005000))); /* A valid but unallocated page. */
    assert(!page_free(UINT64_C(0x80004000))); /* Descriptor storage. */
    assert(!page_free(UINT64_C(0x80002000))); /* Earlier boot allocation. */
    assert(!page_free(UINT64_C(0x80003000))); /* Unaligned reservation covers this page. */
    assert(!page_free(UINT64_C(0x90000000))); /* Disabled RAM and outside managed spans. */

    interrupts_enabled = true;
    for (size_t i = 0; i < count; ++i) {
        const struct page *page = page_alloc();
        assert(interrupts_enabled && page != NULL);
        addresses[i] = page_address(page);
        assert(addresses[i] % PAGE_SIZE == 0);
    }

    qsort(addresses, count, sizeof(addresses[0]), compare_addresses);
    for (size_t i = 1; i < count; ++i) {
        assert(addresses[i] != addresses[i - 1]);
    }
    assert(addresses[0] == UINT64_C(0x80005000));
    assert(addresses[count - 1] == UINT64_C(0x100005000));
    assert(page_alloc() == NULL && page_free_count() == 0);
    assert(!page_free(addresses[0] + 1));
    assert(page_free(addresses[0]) && !page_free(addresses[0]));
    const struct page *reused = page_alloc();
    assert(reused != NULL && page_address(reused) == addresses[0] && page_alloc() == NULL);
    for (size_t i = 0; i < count; ++i) {
        assert(page_free(addresses[i]) && !page_free(addresses[i]));
    }
    assert(interrupts_enabled && page_free_count() == count);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    struct boot_memory memory = {0};
    struct boot_allocator boot = {0};

    test_fdt(argv[1], &memory);
    test_boot_allocator(&memory, &boot);
    test_page_allocator(&memory, &boot);
    free(metadata);
    puts("FDT and physical memory tests passed");
    return 0;
}

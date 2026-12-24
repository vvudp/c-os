#include <cos/ioremap.h>

#include <cos/spinlock.h>

#define IO_MAPPING_MAX 32

struct io_mapping {
    size_t first; /* Leading guard page. */
    size_t pages; /* Mapped device pages. */
    size_t offset;
    phys_addr_t physical;
};

static struct spinlock io_lock;

static struct {
    struct address_space *space;
    virt_addr_t base;
    size_t pages;
    struct phys_range ram[BOOT_RAM_MAX];
    size_t ram_count;
    struct io_mapping mappings[IO_MAPPING_MAX];
    struct io_stats stats;
} arena;

bool ioremap_init(struct address_space *space, const struct boot_memory *memory, virt_addr_t base,
                  size_t pages)
{
    if (arena.space != NULL || space == NULL || memory == NULL || address_space_current() != space ||
        base == 0 || base % PAGE_SIZE != 0 || pages < 3 ||
        pages > (UINTPTR_MAX - base) / PAGE_SIZE || memory->ram_count > BOOT_RAM_MAX) {
        return false;
    }

    struct vm_mapping ignored;
    for (size_t i = 0; i < pages; ++i) {
        if (address_space_lookup(space, base + i * PAGE_SIZE, &ignored)) {
            return false;
        }
    }

    for (size_t i = 0; i < memory->ram_count; ++i) {
        arena.ram[i] = memory->ram[i];
    }
    arena.ram_count = memory->ram_count;
    arena.base = base;
    arena.pages = pages;
    arena.space = space;
    return true;
}

static bool device_span(phys_addr_t start, uint64_t length)
{
    if (length > UINT64_MAX - start) {
        return false;
    }

    phys_addr_t end = start + length;
    for (size_t i = 0; i < arena.ram_count; ++i) {
        if (start < arena.ram[i].end && arena.ram[i].start < end) {
            return false;
        }
    }
    return true;
}

static struct io_mapping *free_entry(void)
{
    for (size_t i = 0; i < IO_MAPPING_MAX; ++i) {
        if (arena.mappings[i].pages == 0) {
            return &arena.mappings[i];
        }
    }
    return NULL;
}

static bool find_gap(size_t pages, size_t *first)
{
    size_t needed = pages + 2; /* One guard on each side. */
    size_t start = 0;
    while (start <= arena.pages - needed) {
        size_t next = start;
        for (size_t i = 0; i < IO_MAPPING_MAX; ++i) {
            const struct io_mapping *entry = &arena.mappings[i];
            size_t end = entry->first + entry->pages + 2;
            if (entry->pages != 0 && start < end && entry->first < start + needed &&
                end > next) {
                next = end;
            }
        }
        if (next == start) {
            *first = start;
            return true;
        }
        start = next;
    }
    return false;
}

static virt_addr_t data_base(const struct io_mapping *entry)
{
    return arena.base + (entry->first + 1) * PAGE_SIZE;
}

static void unmap_prefix(virt_addr_t base, size_t pages)
{
    /* The arena is exclusive. The caller has already established these mappings. */
    for (size_t i = 0; i < pages; ++i) {
        address_space_unmap(arena.space, base + i * PAGE_SIZE, NULL);
    }
}

volatile void *ioremap(phys_addr_t address, size_t size)
{
    if (arena.space == NULL || address_space_current() != arena.space || size == 0) {
        return NULL;
    }

    size_t offset = (size_t)(address & (PAGE_SIZE - 1));
    if (size > SIZE_MAX - offset) {
        return NULL;
    }
    size_t pages = (size + offset - 1) / PAGE_SIZE + 1;
    phys_addr_t physical = address - offset;
    if (pages > arena.pages - 2 || !device_span(physical, pages * PAGE_SIZE)) {
        return NULL;
    }

    bool enabled = spin_lock_irqsave(&io_lock);
    struct io_mapping *entry = free_entry();
    size_t first;
    if (entry == NULL || !find_gap(pages, &first)) {
        spin_unlock_irqrestore(&io_lock, enabled);
        return NULL;
    }

    virt_addr_t base = arena.base + (first + 1) * PAGE_SIZE;
    size_t mapped = 0;
    for (; mapped < pages; ++mapped) {
        uint64_t offset_in_view = mapped * PAGE_SIZE;
        if (!address_space_map(arena.space, base + offset_in_view, physical + offset_in_view,
                               VM_READ | VM_WRITE)) {
            unmap_prefix(base, mapped);
            spin_unlock_irqrestore(&io_lock, enabled);
            return NULL;
        }
    }

    *entry = (struct io_mapping){first, pages, offset, physical};
    ++arena.stats.mappings;
    arena.stats.mapped_pages += pages;
    spin_unlock_irqrestore(&io_lock, enabled);
    return (volatile void *)(base + offset);
}

static bool still_mapped(const struct io_mapping *entry)
{
    virt_addr_t base = data_base(entry);
    struct vm_mapping page;
    for (size_t i = 0; i < entry->pages; ++i) {
        if (!address_space_lookup(arena.space, base + i * PAGE_SIZE, &page) ||
            page.address != entry->physical + i * PAGE_SIZE) {
            return false;
        }
    }
    return true;
}

bool iounmap(const volatile void *mapping)
{
    if (arena.space == NULL || address_space_current() != arena.space || mapping == NULL) {
        return false;
    }

    bool enabled = spin_lock_irqsave(&io_lock);
    bool removed = false;
    for (size_t i = 0; i < IO_MAPPING_MAX; ++i) {
        struct io_mapping *entry = &arena.mappings[i];
        if (entry->pages == 0 || (uintptr_t)mapping != data_base(entry) + entry->offset) {
            continue;
        }

        if (still_mapped(entry)) {
            unmap_prefix(data_base(entry), entry->pages);
            --arena.stats.mappings;
            arena.stats.mapped_pages -= entry->pages;
            *entry = (struct io_mapping){0};
            removed = true;
        }
        break;
    }
    spin_unlock_irqrestore(&io_lock, enabled);
    return removed;
}

void ioremap_read_stats(struct io_stats *out)
{
    bool enabled = spin_lock_irqsave(&io_lock);
    *out = arena.stats;
    spin_unlock_irqrestore(&io_lock, enabled);
}

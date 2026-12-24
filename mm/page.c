#include <cos/page.h>

#include <cos/spinlock.h>

enum page_state {
    PAGE_INTERIOR,
    PAGE_FREE,
    PAGE_ALLOCATED,
};

struct page {
    phys_addr_t address;
    struct page *next;
    struct page *prev;
    unsigned int order;
    enum page_state state;
};

struct page_span {
    struct phys_range range;
    struct page *pages;
};

static struct spinlock page_lock;

static struct page_span spans[BOOT_FREE_MAX];
static size_t span_count;
static struct page *free_lists[PAGE_MAX_ORDER + 1];
static size_t free_count;
static size_t managed_count;
static bool initialized;

static size_t block_pages(unsigned int order)
{
    return (size_t)1 << order;
}

static void insert_free(struct page *page, unsigned int order)
{
    struct page *next = free_lists[order];
    page->prev = NULL;
    page->next = next;
    page->order = order;
    page->state = PAGE_FREE;
    if (next != NULL) {
        next->prev = page;
    }
    free_lists[order] = page;
}

static void remove_free(struct page *page)
{
    if (page->prev != NULL) {
        page->prev->next = page->next;
    } else {
        free_lists[page->order] = page->next;
    }
    if (page->next != NULL) {
        page->next->prev = page->prev;
    }
    page->next = NULL;
    page->prev = NULL;
    page->state = PAGE_INTERIOR;
}

static void init_span(struct page *pages, struct phys_range range)
{
    size_t count = (size_t)((range.end - range.start) / PAGE_SIZE);
    for (size_t i = 0; i < count; ++i) {
        pages[i] = (struct page){.address = range.start + i * PAGE_SIZE};
    }

    /* Seed the largest physically aligned block that fits at each address. */
    for (size_t i = 0; i < count;) {
        unsigned int order = PAGE_MAX_ORDER;
        phys_addr_t pfn = pages[i].address / PAGE_SIZE;
        while (block_pages(order) > count - i || (pfn & (block_pages(order) - 1)) != 0) {
            --order;
        }
        insert_free(&pages[i], order);
        i += block_pages(order);
    }
    free_count += count;
}

bool page_allocator_init(struct boot_allocator *boot, boot_map_fn map)
{
    if (initialized || boot->sealed || map == NULL) {
        return false;
    }

    size_t capacity = 0;
    for (size_t i = 0; i < boot->count; ++i) {
        uint64_t pages = (boot->free[i].end - boot->free[i].start) / PAGE_SIZE;
        if (pages > SIZE_MAX / sizeof(struct page) - capacity) {
            return false;
        }
        capacity += (size_t)pages;
    }

    struct boot_allocator remaining = *boot;
    phys_addr_t storage;
    size_t bytes = capacity * sizeof(struct page);
    if (!boot_alloc(&remaining, bytes, PAGE_SIZE, &storage)) {
        return false;
    }

    /* Keep at least one managed page, even on a very small memory map. */
    bool available = false;
    for (size_t i = 0; i < remaining.count; ++i) {
        if (remaining.free[i].start < remaining.free[i].end) {
            available = true;
            break;
        }
    }
    if (!available) {
        return false;
    }

    struct page *descriptor = map(storage, bytes);
    if (descriptor == NULL || (uintptr_t)descriptor % _Alignof(struct page) != 0) {
        return false;
    }

    for (size_t i = 0; i < remaining.count; ++i) {
        struct phys_range range = remaining.free[i];
        if (range.start == range.end) {
            continue;
        }

        spans[span_count++] = (struct page_span){range, descriptor};
        init_span(descriptor, range);
        descriptor += (range.end - range.start) / PAGE_SIZE;
    }

    remaining.sealed = true;
    *boot = remaining;
    managed_count = free_count;
    initialized = true;
    return true;
}

const struct page *page_alloc_order(unsigned int order)
{
    if (order > PAGE_MAX_ORDER) {
        return NULL;
    }

    bool enabled = spin_lock_irqsave(&page_lock);
    unsigned int found = order;
    while (found <= PAGE_MAX_ORDER && free_lists[found] == NULL) {
        ++found;
    }
    if (found > PAGE_MAX_ORDER) {
        spin_unlock_irqrestore(&page_lock, enabled);
        return NULL;
    }

    struct page *page = free_lists[found];
    remove_free(page);
    while (found > order) {
        --found;
        insert_free(page + block_pages(found), found);
    }
    page->order = order;
    page->state = PAGE_ALLOCATED;
    free_count -= block_pages(order);
    spin_unlock_irqrestore(&page_lock, enabled);
    return page;
}

const struct page *page_alloc(void)
{
    return page_alloc_order(0);
}

phys_addr_t page_address(const struct page *page)
{
    return page->address;
}

static void release_block(const struct page_span *span, struct page *page, unsigned int order)
{
    free_count += block_pages(order);
    page->state = PAGE_INTERIOR;
    while (order < PAGE_MAX_ORDER) {
        phys_addr_t buddy_address = page->address ^ (PAGE_SIZE * block_pages(order));
        if (buddy_address < span->range.start || buddy_address >= span->range.end) {
            break;
        }
        struct page *buddy = &span->pages[(buddy_address - span->range.start) / PAGE_SIZE];
        if (buddy->state != PAGE_FREE || buddy->order != order) {
            break;
        }

        remove_free(buddy);
        if (buddy_address < page->address) {
            page = buddy;
        }
        ++order;
    }
    insert_free(page, order);
}

bool page_free_order(phys_addr_t address, unsigned int order)
{
    if (order > PAGE_MAX_ORDER || (address & (PAGE_SIZE * block_pages(order) - 1)) != 0) {
        return false;
    }

    /* The spans and addresses are immutable after init. */
    for (size_t i = 0; i < span_count; ++i) {
        const struct page_span *span = &spans[i];
        if (address >= span->range.start && address < span->range.end) {
            struct page *page = &span->pages[(address - span->range.start) / PAGE_SIZE];
            bool enabled = spin_lock_irqsave(&page_lock);
            bool allocated = page->state == PAGE_ALLOCATED && page->order == order;
            if (allocated) {
                release_block(span, page, order);
            }
            spin_unlock_irqrestore(&page_lock, enabled);
            return allocated;
        }
    }
    return false;
}

bool page_free(phys_addr_t address)
{
    return page_free_order(address, 0);
}

size_t page_free_count(void)
{
    bool enabled = spin_lock_irqsave(&page_lock);
    size_t count = free_count;
    spin_unlock_irqrestore(&page_lock, enabled);
    return count;
}

size_t page_managed_count(void)
{
    return managed_count;
}

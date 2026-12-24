#include <cos/heap.h>

#include <cos/spinlock.h>
#include <cos/memory.h>

#define HEAP_ALIGNMENT _Alignof(max_align_t)
#define ALIGNED_SIZE(n) (((n) + HEAP_ALIGNMENT - 1) & ~(HEAP_ALIGNMENT - 1))

struct slab {
    struct slab *next;
    phys_addr_t physical;
    size_t used;
};

struct slab_cache {
    size_t payload;
    struct slab *slabs;
};

struct large_object {
    struct large_object *next;
    phys_addr_t physical;
    size_t requested;
    unsigned int order;
};

static struct spinlock heap_lock;

static struct slab_cache caches[] = {
    {.payload = 16}, {.payload = 32}, {.payload = 64}, {.payload = 128},
    {.payload = 256}, {.payload = 512}, {.payload = 1024}, {.payload = 2048},
};

static boot_map_fn map_heap;
static struct large_object *large_objects;
static struct heap_stats stats;

_Static_assert(PAGE_SIZE % HEAP_ALIGNMENT == 0, "heap alignment must divide page size");
_Static_assert(ALIGNED_SIZE(sizeof(struct slab)) + ALIGNED_SIZE(sizeof(size_t)) +
               ALIGNED_SIZE(2048) <= PAGE_SIZE, "largest slab object must fit");

bool kheap_init(boot_map_fn map)
{
    if (map == NULL || map_heap != NULL) {
        return false;
    }
    map_heap = map;
    return true;
}

static void *alloc_backing(unsigned int order, phys_addr_t *physical)
{
    const struct page *page = page_alloc_order(order);
    if (page == NULL) {
        return NULL;
    }

    phys_addr_t address = page_address(page);
    void *memory = map_heap(address, (size_t)PAGE_SIZE << order);
    if (memory == NULL || (uintptr_t)memory % HEAP_ALIGNMENT != 0) {
        page_free_order(address, order);
        return NULL;
    }
    *physical = address;
    return memory;
}

static size_t slot_stride(const struct slab_cache *cache)
{
    return ALIGNED_SIZE(sizeof(size_t)) + ALIGNED_SIZE(cache->payload);
}

static unsigned char *slab_slots(struct slab *slab)
{
    return (unsigned char *)slab + ALIGNED_SIZE(sizeof(*slab));
}

static void *alloc_slab(struct slab_cache *cache, size_t size)
{
    size_t stride = slot_stride(cache);
    size_t count = (PAGE_SIZE - ALIGNED_SIZE(sizeof(struct slab))) / stride;
    struct slab *slab = cache->slabs;
    while (slab != NULL && slab->used == count) {
        slab = slab->next;
    }

    if (slab == NULL) {
        phys_addr_t physical;
        slab = alloc_backing(0, &physical);
        if (slab == NULL) {
            return NULL;
        }

        *slab = (struct slab){.next = cache->slabs, .physical = physical};
        memset(slab_slots(slab), 0, count * stride);
        cache->slabs = slab;
        ++stats.slab_pages;
    }

    unsigned char *slot = slab_slots(slab);
    for (size_t i = 0; i < count; ++i, slot += stride) {
        size_t *requested = (size_t *)slot;
        if (*requested == 0) {
            *requested = size;
            ++slab->used;
            return slot + ALIGNED_SIZE(sizeof(*requested));
        }
    }
    return NULL;
}

static void *alloc_large(size_t size)
{
    const size_t header = ALIGNED_SIZE(sizeof(struct large_object));
    if (size > SIZE_MAX - header) {
        return NULL;
    }

    size_t required = (size + header - 1) / PAGE_SIZE + 1;
    unsigned int order = 0;
    while (((size_t)1 << order) < required) {
        if (order == PAGE_MAX_ORDER) {
            return NULL;
        }
        ++order;
    }

    phys_addr_t physical;
    struct large_object *object = alloc_backing(order, &physical);
    if (object == NULL) {
        return NULL;
    }

    *object = (struct large_object){large_objects, physical, size, order};
    large_objects = object;
    stats.large_pages += (size_t)1 << order;
    return (unsigned char *)object + header;
}

void *kmalloc(size_t size)
{
    if (map_heap == NULL || size == 0) {
        return NULL;
    }

    bool enabled = spin_lock_irqsave(&heap_lock);
    void *result = NULL;
    if (size <= UINT64_MAX - stats.live_bytes && stats.live_objects != SIZE_MAX) {
        size_t index = 0;
        while (index < sizeof(caches) / sizeof(caches[0]) && size > caches[index].payload) {
            ++index;
        }

        result = index < sizeof(caches) / sizeof(caches[0]) ? alloc_slab(&caches[index], size)
                                                          : alloc_large(size);
        if (result != NULL) {
            ++stats.live_objects;
            stats.live_bytes += size;
        }
    }
    spin_unlock_irqrestore(&heap_lock, enabled);
    return result;
}

static bool free_slab_slot(struct slab **link, size_t *requested)
{
    struct slab *slab = *link;
    size_t size = *requested;
    if (size == 0) {
        return false;
    }

    if (slab->used == 1) {
        struct slab *next = slab->next;
        if (!page_free(slab->physical)) {
            return false;
        }
        *link = next;
        --stats.slab_pages;
    } else {
        *requested = 0;
        --slab->used;
    }

    stats.live_bytes -= size;
    --stats.live_objects;
    return true;
}

static bool free_object(uintptr_t address)
{
    for (size_t i = 0; i < sizeof(caches) / sizeof(caches[0]); ++i) {
        struct slab_cache *cache = &caches[i];
        size_t stride = slot_stride(cache);
        size_t count = (PAGE_SIZE - ALIGNED_SIZE(sizeof(struct slab))) / stride;
        for (struct slab **link = &cache->slabs; *link != NULL; link = &(*link)->next) {
            unsigned char *slots = slab_slots(*link);
            uintptr_t first = (uintptr_t)(slots + ALIGNED_SIZE(sizeof(size_t)));
            if (address >= first && address - first < count * stride &&
                (address - first) % stride == 0) {
                size_t *requested = (size_t *)(slots + (address - first));
                return free_slab_slot(link, requested);
            }
        }
    }

    for (struct large_object **link = &large_objects; *link != NULL; link = &(*link)->next) {
        struct large_object *object = *link;
        if (address == (uintptr_t)((unsigned char *)object + ALIGNED_SIZE(sizeof(*object)))) {
            struct large_object *next = object->next;
            size_t size = object->requested;
            unsigned int order = object->order;
            if (!page_free_order(object->physical, order)) {
                return false;
            }
            *link = next;
            stats.large_pages -= (size_t)1 << order;
            stats.live_bytes -= size;
            --stats.live_objects;
            return true;
        }
    }
    return false;
}

bool kfree(void *pointer)
{
    if (pointer == NULL) {
        return true;
    }
    bool enabled = spin_lock_irqsave(&heap_lock);
    bool freed = free_object((uintptr_t)pointer);
    spin_unlock_irqrestore(&heap_lock, enabled);
    return freed;
}

void kheap_read_stats(struct heap_stats *out)
{
    bool enabled = spin_lock_irqsave(&heap_lock);
    *out = stats;
    spin_unlock_irqrestore(&heap_lock, enabled);
}

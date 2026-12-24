#include <cos/boot_memory.h>

static bool add_range(struct phys_range *ranges, size_t *count, size_t capacity,
                      phys_addr_t start, uint64_t size)
{
    if (size == 0) {
        return true;
    }
    if (size > UINT64_MAX - start) {
        return false;
    }

    phys_addr_t end = start + size;
    size_t first = 0;
    while (first < *count && ranges[first].end < start) {
        ++first;
    }

    size_t after = first;
    while (after < *count && ranges[after].start <= end) {
        if (ranges[after].start < start) {
            start = ranges[after].start;
        }
        if (ranges[after].end > end) {
            end = ranges[after].end;
        }
        ++after;
    }

    if (after == first) {
        if (*count == capacity) {
            return false;
        }
        for (size_t index = *count; index > first; --index) {
            ranges[index] = ranges[index - 1];
        }
        ++*count;
    } else {
        for (size_t source = after, dest = first + 1; source < *count; ++source, ++dest) {
            ranges[dest] = ranges[source];
        }
        *count -= after - first - 1;
    }

    ranges[first] = (struct phys_range){start, end};
    return true;
}

bool boot_memory_add_ram(struct boot_memory *memory, phys_addr_t start, uint64_t size)
{
    return add_range(memory->ram, &memory->ram_count, BOOT_RAM_MAX, start, size);
}

bool boot_memory_reserve(struct boot_memory *memory, phys_addr_t start, uint64_t size)
{
    return add_range(memory->reserved, &memory->reserved_count, BOOT_RESERVED_MAX, start, size);
}

static bool align_up(uint64_t value, uint64_t alignment, uint64_t *out)
{
    uint64_t padding = (UINT64_C(0) - value) & (alignment - 1);
    if (padding > UINT64_MAX - value) {
        return false;
    }
    *out = value + padding;
    return true;
}

/* Gaps are emitted in ascending order. A reservation can add at most one gap. */
static void add_free_gap(struct boot_allocator *boot, phys_addr_t start, phys_addr_t end)
{
    end &= ~(PAGE_SIZE - 1);
    if (align_up(start, PAGE_SIZE, &start) && start < end) {
        boot->free[boot->count++] = (struct phys_range){start, end};
    }
}

bool boot_allocator_init(struct boot_allocator *boot, const struct boot_memory *memory)
{
    if (boot->count != 0 || boot->sealed) {
        return false;
    }
    for (size_t index = 0; index < memory->ram_count; ++index) {
        phys_addr_t cursor = memory->ram[index].start;
        phys_addr_t end = memory->ram[index].end;
        for (size_t i = 0; i < memory->reserved_count && cursor < end; ++i) {
            struct phys_range reserved = memory->reserved[i];
            if (reserved.end <= cursor) {
                continue;
            }
            if (reserved.start >= end) {
                break;
            }
            add_free_gap(boot, cursor, reserved.start);
            cursor = reserved.end;
        }
        if (cursor < end) {
            add_free_gap(boot, cursor, end);
        }
    }
    return boot->count != 0;
}

bool boot_alloc(struct boot_allocator *boot, size_t size, uint64_t alignment, phys_addr_t *out)
{
    uint64_t bytes;
    if (boot->sealed || out == NULL || size == 0 || alignment == 0 ||
        (alignment & (alignment - 1)) != 0 || !align_up(size, PAGE_SIZE, &bytes)) {
        return false;
    }
    if (alignment < PAGE_SIZE) {
        alignment = PAGE_SIZE;
    }

    for (size_t i = 0; i < boot->count; ++i) {
        struct phys_range *range = &boot->free[i];
        phys_addr_t start;
        if (align_up(range->start, alignment, &start) && start < range->end &&
            bytes <= range->end - start) {
            range->start = start + bytes;
            *out = start;
            return true;
        }
    }
    return false;
}

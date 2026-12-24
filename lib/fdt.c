#include <cos/fdt.h>

#include <cos/memory.h>

#define FDT_MAGIC UINT32_C(0xd00dfeed)
#define FDT_HEADER_SIZE 40U
#define FDT_DEPTH_MAX 32U

enum fdt_token {
    FDT_BEGIN_NODE = 1,
    FDT_END_NODE = 2,
    FDT_PROP = 3,
    FDT_NOP = 4,
    FDT_END = 9,
};

enum node_kind {
    NODE_ROOT,
    NODE_MEMORY,
    NODE_RESERVED_MEMORY,
    NODE_CARVEOUT,
    NODE_CHOSEN,
    NODE_CPUS,
    NODE_CPU,
    NODE_OTHER,
};

struct fdt_slice {
    const uint8_t *data;
    size_t size;
};

struct fdt_node {
    enum node_kind kind;
    bool enabled;
    bool has_children;
    bool memory_type;
    bool cpu_type;
    bool empty_ranges;
    uint32_t address_cells;
    uint32_t size_cells;
    struct fdt_slice reg;
    struct fdt_slice initrd_start;
    struct fdt_slice initrd_end;
};

static uint32_t read_be32(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) | bytes[3];
}

static uint64_t read_cells(const uint8_t *bytes, uint32_t cells)
{
    return cells == 2 ? (uint64_t)read_be32(bytes) << 32 | read_be32(bytes + 4)
                      : read_be32(bytes);
}

static bool take(struct fdt_slice *input, size_t size, struct fdt_slice *out)
{
    if (size > input->size) {
        return false;
    }

    *out = (struct fdt_slice){input->data, size};
    input->data += size;
    input->size -= size;
    return true;
}

static bool take_aligned(struct fdt_slice *input, size_t size, struct fdt_slice *out)
{
    struct fdt_slice padding;
    return take(input, size, out) && take(input, (4 - (size & 3)) & 3, &padding);
}

static bool string_size(struct fdt_slice bytes, size_t *size)
{
    for (size_t i = 0; i < bytes.size; ++i) {
        if (bytes.data[i] == 0) {
            *size = i + 1;
            return true;
        }
    }
    return false;
}

static bool matches(struct fdt_slice string, const char *value, size_t size)
{
    return string.size == size && memcmp(string.data, value, size) == 0;
}

#define IS_STRING(slice, literal) matches(slice, literal, sizeof(literal))

static enum node_kind child_kind(struct fdt_slice name, const struct fdt_node *parent)
{
    if (parent->kind == NODE_RESERVED_MEMORY && parent->enabled) {
        return NODE_CARVEOUT;
    }
    if (parent->kind == NODE_CPUS && parent->enabled && name.size > sizeof("cpu@") &&
        memcmp(name.data, "cpu@", 4) == 0) {
        return NODE_CPU;
    }
    if (parent->kind != NODE_ROOT) {
        return NODE_OTHER;
    }
    if (IS_STRING(name, "memory") ||
        (name.size > sizeof("memory@") && memcmp(name.data, "memory@", 7) == 0)) {
        return NODE_MEMORY;
    }
    if (IS_STRING(name, "reserved-memory")) {
        return NODE_RESERVED_MEMORY;
    }
    if (IS_STRING(name, "chosen")) {
        return NODE_CHOSEN;
    }
    if (IS_STRING(name, "cpus")) {
        return NODE_CPUS;
    }
    return NODE_OTHER;
}

static bool read_property(struct fdt_node *node, struct fdt_slice name, struct fdt_slice value)
{
    if (node->kind == NODE_OTHER) {
        return true;
    }
    if (IS_STRING(name, "status")) {
        size_t size;
        if (!string_size(value, &size) || size != value.size) {
            return false;
        }
        node->enabled = IS_STRING(value, "okay") || IS_STRING(value, "ok");
    } else if (IS_STRING(name, "#address-cells") || IS_STRING(name, "#size-cells")) {
        if (value.size != 4) {
            return false;
        }
        if (IS_STRING(name, "#address-cells")) {
            node->address_cells = read_be32(value.data);
        } else {
            node->size_cells = read_be32(value.data);
        }
    } else if (IS_STRING(name, "ranges")) {
        node->empty_ranges = value.size == 0;
    } else if (IS_STRING(name, "reg")) {
        if (node->reg.data != NULL) {
            return false;
        }
        node->reg = value;
    } else if (IS_STRING(name, "device_type")) {
        node->memory_type = IS_STRING(value, "memory");
        node->cpu_type = IS_STRING(value, "cpu");
    } else if (node->kind == NODE_CHOSEN && IS_STRING(name, "linux,initrd-start")) {
        node->initrd_start = value;
    } else if (node->kind == NODE_CHOSEN && IS_STRING(name, "linux,initrd-end")) {
        node->initrd_end = value;
    }
    return true;
}

static bool read_reg(const struct fdt_node *node, const struct fdt_node *parent,
                     struct boot_memory *memory)
{
    uint32_t address_cells = parent->address_cells;
    uint32_t size_cells = parent->size_cells;
    if (address_cells < 1 || address_cells > 2 || size_cells < 1 || size_cells > 2) {
        return false;
    }

    size_t stride = (address_cells + size_cells) * 4;
    if (node->reg.size == 0 || node->reg.size % stride != 0) {
        return false;
    }

    for (size_t i = 0; i < node->reg.size; i += stride) {
        phys_addr_t start = read_cells(node->reg.data + i, address_cells);
        uint64_t size = read_cells(node->reg.data + i + address_cells * 4, size_cells);
        bool ok = node->kind == NODE_MEMORY ? boot_memory_add_ram(memory, start, size)
                                            : boot_memory_reserve(memory, start, size);
        if (!ok) {
            return false;
        }
    }
    return true;
}

static bool finish_node(const struct fdt_node *node, const struct fdt_node *parent,
                        struct boot_memory *memory, struct fdt_harts *harts)
{
    if (!node->enabled) {
        return true;
    }
    if (node->kind == NODE_MEMORY) {
        return node->memory_type && read_reg(node, parent, memory);
    }
    if (node->kind == NODE_CARVEOUT) {
        /* A dynamic carveout needs a consumer and placement policy. Fail closed. */
        return read_reg(node, parent, memory);
    }
    if (node->kind == NODE_CPU && harts != NULL) {
        uint32_t cells = parent->address_cells;
        if (!node->cpu_type || cells < 1 || cells > 2 || parent->size_cells != 0 ||
            node->reg.size != cells * 4 || harts->count == COS_MAX_CPUS) {
            return false;
        }
        uint64_t hart = read_cells(node->reg.data, cells);
        for (size_t i = 0; i < harts->count; ++i) {
            if (harts->ids[i] == hart) {
                return false;
            }
        }
        harts->ids[harts->count++] = hart;
    }
    if (node->kind == NODE_RESERVED_MEMORY) {
        return node->empty_ranges && node->address_cells == parent->address_cells &&
               node->size_cells == parent->size_cells;
    }
    if (node->kind == NODE_CHOSEN &&
        (node->initrd_start.data != NULL || node->initrd_end.data != NULL)) {
        size_t start_size = node->initrd_start.size;
        size_t end_size = node->initrd_end.size;
        if ((start_size != 4 && start_size != 8) || (end_size != 4 && end_size != 8)) {
            return false;
        }
        phys_addr_t start = read_cells(node->initrd_start.data, (uint32_t)(start_size / 4));
        phys_addr_t end = read_cells(node->initrd_end.data, (uint32_t)(end_size / 4));
        return start < end && boot_memory_reserve(memory, start, end - start);
    }
    return true;
}

static bool read_structure(struct fdt_slice input, struct fdt_slice strings,
                           struct boot_memory *memory, struct fdt_harts *harts)
{
    struct fdt_node nodes[FDT_DEPTH_MAX];
    size_t depth = 0;
    bool seen_root = false;
    struct fdt_slice word;

    while (take(&input, 4, &word)) {
        uint32_t token = read_be32(word.data);
        if (token == FDT_BEGIN_NODE) {
            size_t size;
            struct fdt_slice name;
            if (depth == FDT_DEPTH_MAX || !string_size(input, &size) ||
                !take_aligned(&input, size, &name)) {
                return false;
            }
            enum node_kind kind = NODE_ROOT;
            if (depth == 0) {
                if (seen_root || size != 1) {
                    return false;
                }
                seen_root = true;
            } else {
                nodes[depth - 1].has_children = true;
                kind = child_kind(name, &nodes[depth - 1]);
            }
            nodes[depth++] = (struct fdt_node){
                .kind = kind, .enabled = true,
                .address_cells = kind == NODE_ROOT ? 2 : 0,
                .size_cells = kind == NODE_ROOT ? 1 : 0,
            };
        } else if (token == FDT_PROP) {
            struct fdt_slice data;
            if (depth == 0 || nodes[depth - 1].has_children || !take(&input, 8, &data)) {
                return false;
            }
            uint32_t length = read_be32(data.data);
            uint32_t offset = read_be32(data.data + 4);
            if (offset >= strings.size || !take_aligned(&input, length, &data)) {
                return false;
            }
            struct fdt_slice name = {strings.data + offset, strings.size - offset};
            if (!string_size(name, &name.size) ||
                !read_property(&nodes[depth - 1], name, data)) {
                return false;
            }
        } else if (token == FDT_END_NODE) {
            if (depth == 0) {
                return false;
            }
            --depth;
            if (!finish_node(&nodes[depth], depth != 0 ? &nodes[depth - 1] : NULL, memory, harts)) {
                return false;
            }
        } else if (token == FDT_END) {
            return seen_root && depth == 0 && input.size == 0 && memory->ram_count != 0;
        } else if (token != FDT_NOP) {
            return false;
        }
    }
    return false;
}

static bool read_reservations(struct fdt_slice input, struct boot_memory *memory)
{
    struct fdt_slice entry;
    while (take(&input, 16, &entry)) {
        phys_addr_t address = read_cells(entry.data, 2);
        uint64_t size = read_cells(entry.data + 8, 2);
        if (address == 0 && size == 0) {
            return true;
        }
        if (!boot_memory_reserve(memory, address, size)) {
            return false;
        }
    }
    return false;
}

bool fdt_read_boot(const void *blob, size_t available, struct boot_memory *memory,
                   size_t *blob_size, struct fdt_harts *harts)
{
    const uint8_t *header = blob;
    if (blob == NULL || memory == NULL || blob_size == NULL ||
        available < FDT_HEADER_SIZE || read_be32(header) != FDT_MAGIC) {
        return false;
    }

    uint32_t total = read_be32(header + 4);
    uint32_t structure = read_be32(header + 8);
    uint32_t strings = read_be32(header + 12);
    uint32_t reservations = read_be32(header + 16);
    uint32_t version = read_be32(header + 20);
    uint32_t compatible = read_be32(header + 24);
    uint32_t strings_size = read_be32(header + 32);
    uint32_t structure_size = read_be32(header + 36);
    if (total > available || version < 17 || compatible > 17 ||
        reservations < FDT_HEADER_SIZE || (reservations & 7) != 0 ||
        structure < reservations || (structure & 3) != 0 || strings < structure ||
        strings > total || structure_size > strings - structure || strings_size > total - strings) {
        return false;
    }

    struct boot_memory parsed = {0};
    struct fdt_harts detected = {0};
    if (!read_reservations((struct fdt_slice){header + reservations, structure - reservations},
                           &parsed) ||
        !read_structure((struct fdt_slice){header + structure, structure_size},
                        (struct fdt_slice){header + strings, strings_size}, &parsed,
                        harts == NULL ? NULL : &detected)) {
        return false;
    }

    *memory = parsed;
    *blob_size = total;
    if (harts != NULL) {
        *harts = detected;
    }
    return true;
}

bool fdt_read_memory(const void *blob, size_t available, struct boot_memory *memory,
                     size_t *blob_size)
{
    return fdt_read_boot(blob, available, memory, blob_size, NULL);
}

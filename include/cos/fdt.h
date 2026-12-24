#ifndef COS_FDT_H
#define COS_FDT_H

#include <cos/boot_memory.h>
#include <cos/cpu.h>

struct fdt_harts {
    uint64_t ids[COS_MAX_CPUS];
    size_t count;
};

/*
 * The caller supplies a readable firmware buffer and its upper bound. On
 * success the outputs own numeric ranges and do not borrow the blob.
 * On failure neither output changes.
 */
bool fdt_read_memory(const void *blob, size_t available, struct boot_memory *memory,
                     size_t *blob_size);
bool fdt_read_boot(const void *blob, size_t available, struct boot_memory *memory,
                   size_t *blob_size, struct fdt_harts *harts);

#endif

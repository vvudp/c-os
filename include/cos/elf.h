#ifndef COS_ELF_H
#define COS_ELF_H

#include <cos/address_space.h>
#include <cos/page.h>

#define ELF_MAX_SEGMENTS 16U
#ifdef COS_DEVELOPMENT
#define USER_IMAGE_PAGES 2048U
#define USER_STACK_PAGES 64U
#else
#define USER_IMAGE_PAGES 256U
#define USER_STACK_PAGES 4U
#endif
#define USER_VA_START ((virt_addr_t)0x10000)
#define USER_STACK_TOP ((virt_addr_t)0x10000000)
#define USER_STACK_BASE (USER_STACK_TOP - USER_STACK_PAGES * PAGE_SIZE)
#define USER_IMAGE_END (USER_STACK_BASE - PAGE_SIZE)

struct elf_segment {
    virt_addr_t address;
    size_t offset;
    size_t filesz;
    size_t pages;
    unsigned int permissions;
};

struct elf_image {
    virt_addr_t entry;
    size_t count;
    struct elf_segment segments[ELF_MAX_SEGMENTS];
};

bool elf_read_user(const void *file, size_t size, struct elf_image *image);

#endif

#include <cos/elf.h>

#include <cos/memory.h>
#include <uapi/cos/syscall.h>

enum {
    ELF_HEADER_SIZE = 64,
    ELF_PROGRAM_SIZE = 56,
    ELF_EXEC = 2,
    ELF_RISCV = 243,
    PT_NULL = 0,
    PT_LOAD = 1,
    PT_NOTE = 4,
    PT_PHDR = 6,
    PT_RISCV_ATTRIBUTES = 0x70000003,
    PT_GNU_STACK = 0x6474e551,
    PF_X = 1,
    PF_W = 2,
    PF_R = 4,
};

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return le16(p) | (uint32_t)le16(p + 2) << 16;
}

static uint64_t le64(const uint8_t *p)
{
    return le32(p) | (uint64_t)le32(p + 4) << 32;
}

static bool in_file(size_t size, uint64_t offset, uint64_t length)
{
    return offset <= size && length <= size - offset;
}

static bool native_note(const uint8_t *note, uint64_t size)
{
    return size == 24 && le32(note) == 5 && le32(note + 4) == 4 &&
           le32(note + 8) == COS_ABI_NOTE_TYPE && memcmp(note + 12, "C-OS", 5) == 0 &&
           le32(note + 20) == COS_ABI_VERSION;
}

static bool add_segment(struct elf_image *image, const uint8_t *ph, size_t size,
                        size_t *pages_used, bool *entry_found)
{
    uint32_t flags = le32(ph + 4);
    uint64_t offset = le64(ph + 8);
    uint64_t va = le64(ph + 16);
    uint64_t filesz = le64(ph + 32);
    uint64_t memsz = le64(ph + 40);
    uint64_t align = le64(ph + 48);

    if (va < USER_VA_START || va >= USER_IMAGE_END || memsz > USER_IMAGE_END - va ||
        filesz > memsz || !in_file(size, offset, filesz) ||
        (va | offset) % PAGE_SIZE != 0 || align < PAGE_SIZE || (align & (align - 1)) != 0 ||
        (va ^ offset) % align != 0 || (flags & ~(PF_R | PF_W | PF_X)) != 0 ||
        (flags & PF_R) == 0 || (flags & (PF_W | PF_X)) == (PF_W | PF_X)) {
        return false;
    }
    if (memsz == 0) {
        return true;
    }

    size_t pages = (size_t)((memsz - 1) / PAGE_SIZE + 1);
    uint64_t end = va + pages * PAGE_SIZE;
    if (pages > USER_IMAGE_PAGES - *pages_used) {
        return false;
    }
    for (size_t i = 0; i < image->count; ++i) {
        const struct elf_segment *other = &image->segments[i];
        if (va < other->address + other->pages * PAGE_SIZE && other->address < end) {
            return false;
        }
    }

    unsigned int permissions = VM_READ | VM_USER;
    if ((flags & PF_X) != 0) {
        permissions |= VM_EXEC;
        *entry_found |= image->entry >= va && image->entry < va + filesz;
    }
    if ((flags & PF_W) != 0) {
        permissions |= VM_WRITE;
    }
    image->segments[image->count++] = (struct elf_segment){
        (virt_addr_t)va, (size_t)offset, (size_t)filesz, pages, permissions,
    };
    *pages_used += pages;
    return true;
}

bool elf_read_user(const void *file, size_t size, struct elf_image *image)
{
    const uint8_t *bytes = file;
    static const uint8_t ident[] = {0x7f, 'E', 'L', 'F', 2, 1, 1};
    if (bytes == NULL || image == NULL || size < ELF_HEADER_SIZE ||
        memcmp(bytes, ident, sizeof(ident)) != 0 || le16(bytes + 16) != ELF_EXEC ||
        le16(bytes + 18) != ELF_RISCV || le32(bytes + 20) != 1 ||
        (le32(bytes + 48) & ~UINT32_C(1)) != 0 || le16(bytes + 52) != ELF_HEADER_SIZE ||
        le16(bytes + 54) != ELF_PROGRAM_SIZE) {
        return false;
    }

    uint64_t entry = le64(bytes + 24);
    uint64_t phoff = le64(bytes + 32);
    size_t phnum = le16(bytes + 56);
    if (entry < USER_VA_START || entry >= USER_IMAGE_END || (entry & 1) != 0 ||
        phoff < ELF_HEADER_SIZE || phnum == 0 || phnum > ELF_MAX_SEGMENTS ||
        !in_file(size, phoff, phnum * ELF_PROGRAM_SIZE)) {
        return false;
    }

    struct elf_image parsed = {.entry = (virt_addr_t)entry};
    size_t pages_used = USER_STACK_PAGES;
    bool entry_found = false;
    bool abi_found = false;
    for (size_t i = 0; i < phnum; ++i) {
        const uint8_t *ph = bytes + (size_t)phoff + i * ELF_PROGRAM_SIZE;
        uint32_t type = le32(ph);
        if (type == PT_LOAD) {
            if (!add_segment(&parsed, ph, size, &pages_used, &entry_found)) {
                return false;
            }
        } else if (type == PT_NOTE) {
            uint64_t at = le64(ph + 8);
            uint64_t length = le64(ph + 32);
            if (abi_found || !in_file(size, at, length) ||
                !native_note(bytes + (size_t)at, length)) {
                return false;
            }
            abi_found = true;
        } else if (type != PT_NULL && type != PT_PHDR && type != PT_RISCV_ATTRIBUTES &&
                   !(type == PT_GNU_STACK && (le32(ph + 4) & PF_X) == 0)) {
            return false;
        }
    }
    if (!abi_found || !entry_found) {
        return false;
    }
    *image = parsed;
    return true;
}

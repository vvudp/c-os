#include "process_internal.h"

#include <cos/heap.h>
#include <cos/irq.h>
#include <cos/memory.h>
#include <uapi/cos/process.h>
#include <uapi/cos/syscall.h>

#define MMAP_START ((virt_addr_t)0x02000000)
#define MMAP_END ((virt_addr_t)0x08000000)

/* argc, both terminated pointer vectors, then AT_NULL and its value. */
#define STACK_WORDS (2 * PROCESS_ARG_MAX + 5)

_Static_assert((user_word_t)USER_STACK_TOP == USER_STACK_TOP, "stack must fit a user pointer");
_Static_assert(PAGE_SIZE % ARCH_USER_STACK_ALIGN == 0, "stack page alignment");
_Static_assert(STACK_WORDS * sizeof(user_word_t) + PROCESS_ARG_BYTES <= PAGE_SIZE,
               "initial stack must fit the last page");

struct user_frame {
    size_t refs;
    phys_addr_t physical;
};

/* All users of a shared frame belong to the same CPU-local fork family. */
static void frame_put(struct user_frame *frame)
{
    if (--frame->refs == 0) {
        if (!page_free(frame->physical) || !kfree(frame)) {
            __builtin_trap();
        }
    }
}

static struct user_frame *frame_alloc(struct user_process *process, void **alias)
{
    struct user_frame *frame = kmalloc(sizeof(*frame));
    const struct page *page = frame != NULL ? page_alloc() : NULL;
    if (page == NULL) {
        kfree(frame);
        return NULL;
    }
    *frame = (struct user_frame){1, page_address(page)};
    *alias = process->memory.map_ram(frame->physical, PAGE_SIZE);
    if (*alias == NULL) {
        frame_put(frame);
        return NULL;
    }
    return frame;
}

static struct process_image *new_image(const struct user_process *process)
{
    struct process_image *image = kmalloc(sizeof(*image));
    if (image == NULL) {
        return NULL;
    }
    image->space = (struct address_space){0};
    image->count = 0;
    if (!process->memory.build_space(&image->space, process->memory_context)) {
        kfree(image);
        return NULL;
    }
    return image;
}

void process_destroy_image(struct process_image *image)
{
    if (image == NULL) {
        return;
    }
    if (!address_space_destroy(&image->space)) {
        __builtin_trap();
    }
    /* A sibling process may release a reference when this thread is preempted. */
    bool enabled = irq_local_save();
    while (image->count != 0) {
        frame_put(image->pages[--image->count].frame);
    }
    irq_local_restore(enabled);
    kfree(image);
}

static struct user_mapping *find_page(struct process_image *image, virt_addr_t address)
{
    virt_addr_t base = address & ~(virt_addr_t)(PAGE_SIZE - 1);
    for (size_t i = 0; i < image->count; ++i) {
        if (image->pages[i].address == base) {
            return &image->pages[i];
        }
    }
    return NULL;
}

static void *add_page(struct user_process *process, struct process_image *image, virt_addr_t va,
                      unsigned int permissions, bool mapped, const void *data, size_t length)
{
    if (image->count == USER_IMAGE_PAGES) {
        return NULL;
    }
    void *alias;
    struct user_frame *frame = frame_alloc(process, &alias);
    if (frame == NULL) {
        return NULL;
    }
    memset(alias, 0, PAGE_SIZE);
    if (length != 0) {
        memcpy(alias, data, length);
    }
    if (!address_space_map(&image->space, va, frame->physical, permissions)) {
        frame_put(frame);
        return NULL;
    }
    image->pages[image->count++] = (struct user_mapping){va, frame, permissions, false, mapped};
    return alias;
}

static bool load_segments(struct user_process *process, struct process_image *image,
                          const struct elf_image *elf, const uint8_t *bytes)
{
    for (size_t i = 0; i < elf->count; ++i) {
        const struct elf_segment *segment = &elf->segments[i];
        size_t loaded = 0;
        for (size_t page = 0; page < segment->pages; ++page) {
            size_t count = segment->filesz - loaded;
            if (count > PAGE_SIZE) {
                count = PAGE_SIZE;
            }
            if (add_page(process, image, segment->address + page * PAGE_SIZE, segment->permissions,
                         false, bytes + segment->offset + loaded, count) == NULL) {
                return false;
            }
            loaded += count;
        }
    }
    return true;
}

static bool build_stack(struct user_process *process, struct process_image *image,
                        const struct process_args *args, virt_addr_t *sp)
{
    uint8_t *last = NULL;
    for (virt_addr_t va = USER_STACK_BASE; va < USER_STACK_TOP; va += PAGE_SIZE) {
        last = add_page(process, image, va, VM_READ | VM_WRITE | VM_USER, false, NULL, 0);
        if (last == NULL) {
            return false;
        }
    }
    user_word_t words[STACK_WORDS];
    size_t used = 0;
    size_t text = PAGE_SIZE - args->used;
    words[used++] = args->argc;
    for (size_t i = 0; i < args->argc; ++i) {
        words[used++] = USER_STACK_TOP - PAGE_SIZE + text + args->argv[i];
    }
    words[used++] = 0;
    for (size_t i = 0; i < args->envc; ++i) {
        words[used++] = USER_STACK_TOP - PAGE_SIZE + text + args->envp[i];
    }
    words[used++] = 0;
    words[used++] = 0; /* AT_NULL */
    words[used++] = 0;
    size_t offset = text - used * sizeof(words[0]);
    offset -= offset % ARCH_USER_STACK_ALIGN;
    memcpy(last + text, args->bytes, args->used);
    memcpy(last + offset, words, used * sizeof(words[0]));
    *sp = USER_STACK_TOP - PAGE_SIZE + offset;
    return true;
}

struct process_image *process_load_image(struct user_process *process, const void *elf,
                                         size_t size, const struct process_args *args,
                                         struct user_context *context, int64_t *error)
{
    struct elf_image parsed;
    if (!elf_read_user(elf, size, &parsed)) {
        *error = -COS_ENOEXEC;
        return NULL;
    }
    struct process_image *image = new_image(process);
    virt_addr_t sp;
    if (image == NULL || !load_segments(process, image, &parsed, elf) ||
        !build_stack(process, image, args, &sp)) {
        process_destroy_image(image);
        *error = -COS_ENOMEM;
        return NULL;
    }
    /* execve must not inherit registers from the previous image. */
    *context = (struct user_context){0};
    arch_user_start(context, parsed.entry, sp);
    *error = 0;
    return image;
}

struct process_image *process_clone_image(struct user_process *parent)
{
    struct process_image *copy = new_image(parent);
    if (copy == NULL) {
        return NULL;
    }

    struct process_image *original = parent->image;
    bool enabled = irq_local_save();
    for (size_t i = 0; i < original->count; ++i) {
        struct user_mapping page = original->pages[i];
        page.cow = (page.permissions & VM_WRITE) != 0;
        if (page.frame->refs == SIZE_MAX ||
            !address_space_map(&copy->space, page.address, page.frame->physical,
                               page.permissions & ~VM_WRITE)) {
            irq_local_restore(enabled);
            process_destroy_image(copy);
            return NULL;
        }
        ++page.frame->refs;
        copy->pages[copy->count++] = page;
    }
    for (size_t i = 0; i < original->count; ++i) {
        struct user_mapping *page = &original->pages[i];
        if ((page->permissions & VM_WRITE) != 0 && !page->cow) {
            if (!address_space_protect(&original->space, page->address,
                                       page->permissions & ~VM_WRITE)) {
                __builtin_trap();
            }
            page->cow = true;
        }
    }
    irq_local_restore(enabled);
    return copy;
}

static bool make_writable(struct user_process *process, struct user_mapping *page)
{
    if (page == NULL || (page->permissions & VM_WRITE) == 0) {
        return false;
    }
    if (!page->cow) {
        return true;
    }
    if (page->frame->refs == 1) {
        if (!address_space_protect(&process->image->space, page->address, page->permissions)) {
            __builtin_trap();
        }
    } else {
        void *destination;
        struct user_frame *next = frame_alloc(process, &destination);
        if (next == NULL) {
            return false;
        }
        const void *source = process->memory.map_ram(page->frame->physical, PAGE_SIZE);
        if (source == NULL) {
            frame_put(next);
            return false;
        }
        memcpy(destination, source, PAGE_SIZE);
        if (!address_space_replace(&process->image->space, page->address, next->physical,
                                   page->permissions)) {
            __builtin_trap();
        }
        frame_put(page->frame);
        page->frame = next;
    }
    page->cow = false;
    return true;
}

bool process_cow(struct user_process *process, uint64_t address)
{
    if (address >= USER_STACK_TOP) {
        return false;
    }
    bool enabled = irq_local_save();
    struct user_mapping *page = find_page(process->image, (virt_addr_t)address);
    bool fixed = page != NULL && page->cow && make_writable(process, page);
    irq_local_restore(enabled);
    return fixed;
}

static bool user_range(uint64_t address, size_t size)
{
    return size == 0 || (address >= USER_VA_START && address < USER_STACK_TOP &&
                         size <= USER_STACK_TOP - address);
}

bool process_buffer(struct user_process *process, uint64_t address, void *buffer,
                    size_t size, enum copy_direction direction)
{
    if (!user_range(address, size)) {
        return false;
    }

    bool enabled = irq_local_save();
    bool valid = true;
    uint8_t *bytes = buffer;
    while (size != 0) {
        size_t offset = (size_t)(address % PAGE_SIZE);
        size_t chunk = PAGE_SIZE - offset;
        if (size < chunk) {
            chunk = size;
        }
        struct user_mapping *page = find_page(process->image, (virt_addr_t)address);
        if (page == NULL ||
            (direction != COPY_IN && !make_writable(process, page)) ||
            (direction == COPY_IN && (page->permissions & VM_READ) == 0)) {
            valid = false;
            break;
        }
        void *alias = process->memory.map_ram(page->frame->physical + offset, chunk);
        if (alias == NULL) {
            valid = false;
            break;
        }
        if (direction == COPY_IN) {
            memcpy(bytes, alias, chunk);
            bytes += chunk;
        } else if (direction == COPY_OUT) {
            memcpy(alias, bytes, chunk);
            bytes += chunk;
        }
        address += chunk;
        size -= chunk;
    }
    irq_local_restore(enabled);
    return valid;
}

int64_t process_string(struct user_process *process, uint64_t address, char *buffer,
                       size_t capacity, size_t *size)
{
    for (size_t used = 0; used < capacity;) {
        size_t chunk = PAGE_SIZE - (size_t)(address % PAGE_SIZE);
        if (capacity - used < chunk) {
            chunk = capacity - used;
        }
        if (!process_buffer(process, address, buffer + used, chunk, COPY_IN)) {
            return -COS_EFAULT;
        }
        for (size_t i = 0; i < chunk; ++i) {
            if (buffer[used + i] == 0) {
                *size = used + i + 1;
                return 0;
            }
        }
        used += chunk;
        address += chunk;
    }
    return -COS_ENAMETOOLONG;
}

bool process_executable(struct user_process *process, uint64_t address)
{
    if (address >= USER_IMAGE_END || !arch_user_pc_aligned(address)) {
        return false;
    }
    bool enabled = irq_local_save();
    struct user_mapping *page = find_page(process->image, (virt_addr_t)address);
    bool executable = page != NULL && (page->permissions & VM_EXEC) != 0;
    irq_local_restore(enabled);
    return executable;
}

static void detach_page(struct process_image *image, struct user_mapping *page)
{
    if (!address_space_unmap(&image->space, page->address, NULL)) {
        __builtin_trap();
    }
    frame_put(page->frame);
    *page = image->pages[--image->count];
}

int64_t process_mmap(struct user_process *process, const uint64_t args[6])
{
    uint64_t length = args[1];
    bool anonymous = args[3] == (COS_MAP_PRIVATE | COS_MAP_ANONYMOUS);
    if (length == 0 || length > USER_IMAGE_PAGES * PAGE_SIZE ||
        (args[2] != COS_PROT_READ && args[2] != (COS_PROT_READ | COS_PROT_WRITE)) ||
        (!anonymous && args[3] != COS_MAP_PRIVATE) ||
        (anonymous && (args[4] != UINT64_MAX || args[5] != 0)) ||
        args[5] > SIZE_MAX - length || args[5] % PAGE_SIZE != 0) {
        return -COS_EINVAL;
    }
    size_t pages = (size_t)((length - 1) / PAGE_SIZE + 1);
    size_t span = pages * PAGE_SIZE;
    if (args[0] != 0 && (args[0] < MMAP_START || args[0] > MMAP_END - span ||
                         args[0] % PAGE_SIZE != 0)) {
        return -COS_EINVAL;
    }

    uint8_t *snapshot = NULL;
    if (!anonymous) {
        struct file *file = fd_get(&process->files, args[4]);
        if (!vfs_regular(file)) {
            vfs_file_put(file);
            return -COS_EBADF;
        }
        snapshot = kmalloc((size_t)length);
        int64_t read = snapshot != NULL ? vfs_pread(file, snapshot, (size_t)length, (size_t)args[5])
                                        : -COS_ENOMEM;
        vfs_file_put(file);
        if (read != (int64_t)length) {
            kfree(snapshot);
            return read < 0 ? read : -COS_EINVAL;
        }
    }

    bool enabled = irq_local_save();
    struct process_image *image = process->image;
    int64_t result = -COS_ENOMEM;
    virt_addr_t start = args[0] != 0 ? (virt_addr_t)args[0] : MMAP_START;
    if (pages <= USER_IMAGE_PAGES - image->count) {
        while (start <= MMAP_END - span) {
            virt_addr_t next = start;
            for (size_t i = 0; i < image->count; ++i) {
                virt_addr_t va = image->pages[i].address;
                if (va >= start && va < start + span && va + PAGE_SIZE > next) {
                    next = va + PAGE_SIZE;
                }
            }
            if (next == start) {
                size_t mapped = 0;
                unsigned int permissions = VM_USER | VM_READ |
                    ((args[2] & COS_PROT_WRITE) != 0 ? VM_WRITE : 0);
                while (mapped < pages) {
                    size_t offset = mapped * PAGE_SIZE;
                    size_t count = 0;
                    const void *data = NULL;
                    if (snapshot != NULL) {
                        count = length - offset < PAGE_SIZE ? (size_t)(length - offset) : PAGE_SIZE;
                        data = snapshot + offset;
                    }
                    if (add_page(process, image, start + offset, permissions, true, data, count) == NULL) {
                        break;
                    }
                    ++mapped;
                }
                if (mapped == pages) {
                    result = (int64_t)start;
                } else {
                    while (mapped != 0) {
                        --mapped;
                        detach_page(image, &image->pages[image->count - 1]);
                    }
                }
                break;
            }
            if (args[0] != 0) {
                result = -COS_EEXIST;
                break;
            }
            start = next;
        }
    }
    irq_local_restore(enabled);
    kfree(snapshot);
    return result;
}

int64_t process_munmap(struct user_process *process, uint64_t address, uint64_t length)
{
    if (length == 0 || length > USER_IMAGE_PAGES * PAGE_SIZE ||
        address < MMAP_START || address >= MMAP_END || address % PAGE_SIZE != 0) {
        return -COS_EINVAL;
    }
    uint64_t span = ((length - 1) / PAGE_SIZE + 1) * PAGE_SIZE;
    if (span > MMAP_END - address) {
        return -COS_EINVAL;
    }
    bool enabled = irq_local_save();
    int64_t result = process->running_threads != 0 ? -COS_EBUSY : 0;
    for (uint64_t offset = 0; result == 0 && offset < span; offset += PAGE_SIZE) {
        const struct user_mapping *page = find_page(process->image, (virt_addr_t)(address + offset));
        if (page == NULL || !page->mapped) {
            result = -COS_EINVAL;
        }
    }
    if (result == 0) {
        for (uint64_t offset = 0; offset < span; offset += PAGE_SIZE) {
            detach_page(process->image, find_page(process->image, (virt_addr_t)(address + offset)));
        }
    }
    irq_local_restore(enabled);
    return result;
}

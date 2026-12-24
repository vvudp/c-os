#include "internal.h"

#include <cos/heap.h>
#include <cos/memory.h>
#include <uapi/cos/syscall.h>

#define TMPFS_MAX_FILE (64U * 1024U)

struct tmpfs_file {
    struct spinlock lock;
    uint8_t *bytes;
    size_t size;
    size_t capacity;
};

static int64_t tmpfs_read(void *object, size_t *offset, void *buffer, size_t length)
{
    struct tmpfs_file *file = object;
    bool enabled = spin_lock_irqsave(&file->lock);
    size_t count = *offset < file->size ? file->size - *offset : 0;
    if (length < count) {
        count = length;
    }
    if (count != 0) {
        memcpy(buffer, file->bytes + *offset, count);
        *offset += count;
    }
    spin_unlock_irqrestore(&file->lock, enabled);
    return (int64_t)count;
}

static bool grow(struct tmpfs_file *file, size_t end)
{
    if (end <= file->capacity) {
        return true;
    }
    size_t capacity = file->capacity != 0 ? file->capacity : 256;
    while (capacity < end) {
        capacity *= 2;
    }
    uint8_t *bytes = kmalloc(capacity);
    if (bytes == NULL) {
        return false;
    }
    if (file->size != 0) {
        memcpy(bytes, file->bytes, file->size);
    }
    kfree(file->bytes);
    file->bytes = bytes;
    file->capacity = capacity;
    return true;
}

static int64_t tmpfs_write(void *object, size_t *offset, const void *buffer, size_t length,
                           unsigned int flags)
{
    struct tmpfs_file *file = object;
    bool enabled = spin_lock_irqsave(&file->lock);
    size_t start = (flags & COS_O_APPEND) != 0 ? file->size : *offset;
    int64_t result = -COS_ENOSPC;
    if (start <= TMPFS_MAX_FILE && length <= TMPFS_MAX_FILE - start) {
        size_t end = start + length;
        if (grow(file, end)) {
            if (start > file->size) {
                memset(file->bytes + file->size, 0, start - file->size);
            }
            memcpy(file->bytes + start, buffer, length);
            if (end > file->size) {
                file->size = end;
            }
            *offset = end;
            result = (int64_t)length;
        } else {
            result = -COS_ENOMEM;
        }
    }
    spin_unlock_irqrestore(&file->lock, enabled);
    return result;
}

static int64_t tmpfs_truncate(void *object)
{
    struct tmpfs_file *file = object;
    bool enabled = spin_lock_irqsave(&file->lock);
    kfree(file->bytes);
    file->bytes = NULL;
    file->size = 0;
    file->capacity = 0;
    spin_unlock_irqrestore(&file->lock, enabled);
    return 0;
}

static void tmpfs_release(void *object)
{
    struct tmpfs_file *file = object;
    kfree(file->bytes);
    kfree(file);
}

static const struct file_ops tmpfs_file_ops = {
    .read = tmpfs_read,
    .write = tmpfs_write,
    .truncate = tmpfs_truncate,
    .release = tmpfs_release,
};

static int64_t tmpfs_create(struct inode *inode)
{
    struct tmpfs_file *file = kmalloc(sizeof(*file));
    if (file == NULL) {
        return -COS_ENOMEM;
    }
    *file = (struct tmpfs_file){0};
    inode->ops = &tmpfs_file_ops;
    inode->object = file;
    return 0;
}

const struct fs_ops tmpfs_ops = {.mutable = true, .create_file = tmpfs_create};

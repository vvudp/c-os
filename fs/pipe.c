#include "internal.h"

#include <cos/heap.h>
#include <uapi/cos/syscall.h>

#define PIPE_CAPACITY 4096U

struct pipe;

struct pipe_end {
    struct pipe *pipe;
    bool reading;
};

struct pipe {
    struct spinlock lock;
    struct pipe_end reader;
    struct pipe_end writer;
    bool read_open;
    bool write_open;
    size_t head;
    size_t used;
    uint8_t bytes[PIPE_CAPACITY];
};

static int64_t pipe_read(void *object, size_t *offset, void *buffer, size_t length)
{
    (void)offset;
    struct pipe *pipe = ((struct pipe_end *)object)->pipe;
    uint8_t *bytes = buffer;
    bool enabled = spin_lock_irqsave(&pipe->lock);
    size_t count = length < pipe->used ? length : pipe->used;
    for (size_t i = 0; i < count; ++i) {
        bytes[i] = pipe->bytes[(pipe->head + i) % PIPE_CAPACITY];
    }
    pipe->head = (pipe->head + count) % PIPE_CAPACITY;
    pipe->used -= count;
    int64_t result = count == 0 && pipe->write_open ? -COS_EAGAIN : (int64_t)count;
    spin_unlock_irqrestore(&pipe->lock, enabled);
    return result;
}

static int64_t pipe_write(void *object, size_t *offset, const void *buffer, size_t length,
                          unsigned int flags)
{
    (void)offset;
    (void)flags;
    struct pipe *pipe = ((struct pipe_end *)object)->pipe;
    const uint8_t *bytes = buffer;
    bool enabled = spin_lock_irqsave(&pipe->lock);
    int64_t result = -COS_EPIPE;
    if (pipe->read_open) {
        result = -COS_EAGAIN;
        if (length <= PIPE_CAPACITY - pipe->used) {
            for (size_t i = 0; i < length; ++i) {
                pipe->bytes[(pipe->head + pipe->used + i) % PIPE_CAPACITY] = bytes[i];
            }
            pipe->used += length;
            result = (int64_t)length;
        }
    }
    spin_unlock_irqrestore(&pipe->lock, enabled);
    return result;
}

static uint16_t pipe_poll(void *object)
{
    const struct pipe_end *end = object;
    struct pipe *pipe = end->pipe;
    bool enabled = spin_lock_irqsave(&pipe->lock);
    uint16_t events;
    if (end->reading) {
        events = pipe->used != 0 ? COS_POLLIN : 0;
        if (!pipe->write_open) {
            events |= COS_POLLHUP;
        }
    } else {
        events = !pipe->read_open ? COS_POLLERR : pipe->used < PIPE_CAPACITY ? COS_POLLOUT : 0;
    }
    spin_unlock_irqrestore(&pipe->lock, enabled);
    return events;
}

static void pipe_release(void *object)
{
    const struct pipe_end *end = object;
    struct pipe *pipe = end->pipe;
    bool enabled = spin_lock_irqsave(&pipe->lock);
    if (end->reading) {
        pipe->read_open = false;
    } else {
        pipe->write_open = false;
    }
    bool closed = !pipe->read_open && !pipe->write_open;
    spin_unlock_irqrestore(&pipe->lock, enabled);
    if (closed) {
        kfree(pipe);
    }
}

static const struct file_ops reader_ops = {.read = pipe_read, .poll = pipe_poll,
                                          .release = pipe_release};
static const struct file_ops writer_ops = {.write = pipe_write, .poll = pipe_poll,
                                          .release = pipe_release};

bool pipe_create(struct file *ends[2])
{
    struct pipe *pipe = kmalloc(sizeof(*pipe));
    if (pipe == NULL) {
        return false;
    }
    *pipe = (struct pipe){
        .reader = {pipe, true}, .writer = {pipe, false}, .read_open = true, .write_open = true,
    };
    struct file *reader = file_alloc(&reader_ops, &pipe->reader, COS_O_RDONLY);
    struct file *writer = file_alloc(&writer_ops, &pipe->writer, COS_O_WRONLY);
    if (reader == NULL || writer == NULL) {
        vfs_file_put(reader);
        vfs_file_put(writer);
        kfree(pipe);
        return false;
    }
    ends[0] = reader;
    ends[1] = writer;
    return true;
}

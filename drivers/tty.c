#include <cos/memory.h>
#include <cos/tty.h>
#include <uapi/cos/syscall.h>

static size_t smaller(size_t left, size_t right)
{
    return left < right ? left : right;
}

static int64_t receive(struct tty *tty)
{
    uint16_t status = tty->transport->status(tty->context);
    if ((status & COS_POLLIN) != 0 && tty->count != TTY_RX_CAPACITY) {
        size_t tail = (tty->head + tty->count) % TTY_RX_CAPACITY;
        size_t space = smaller(TTY_RX_CAPACITY - tty->count, TTY_RX_CAPACITY - tail);
        int64_t received = tty->transport->receive(tty->context, tty->input + tail, space);
        if (received > 0) {
            tty->count += (size_t)received;
        }
        return received == 0 ? -COS_EAGAIN : received;
    }
    if ((status & COS_POLLERR) != 0) {
        return -COS_EIO;
    }
    return (status & COS_POLLHUP) != 0 ? 0 : -COS_EAGAIN;
}

static int64_t tty_read(void *object, size_t *offset, void *buffer, size_t length)
{
    (void)offset;
    struct tty *tty = object;
    bool enabled = spin_lock_irqsave(&tty->lock);
    int64_t result = receive(tty);
    if (tty->count != 0) {
        size_t count = smaller(tty->count, length);
        size_t first = smaller(count, TTY_RX_CAPACITY - tty->head);
        memcpy(buffer, tty->input + tty->head, first);
        if (count != first) {
            memcpy((uint8_t *)buffer + first, tty->input, count - first);
        }
        tty->head = (tty->head + count) % TTY_RX_CAPACITY;
        tty->count -= count;
        result = (int64_t)count;
    }
    spin_unlock_irqrestore(&tty->lock, enabled);
    return result;
}

static int64_t flush_lf(struct tty *tty)
{
    if (!tty->pending_lf) {
        return 0;
    }
    int64_t result = tty->transport->transmit(tty->context, "\n", 1);
    if (result == 1) {
        tty->pending_lf = false;
        return 0;
    }
    return result < 0 ? result : -COS_EAGAIN;
}

static int64_t tty_write(void *object, size_t *offset, const void *buffer, size_t length,
                         unsigned int flags)
{
    (void)offset;
    (void)flags;
    struct tty *tty = object;
    const uint8_t *bytes = buffer;
    bool enabled = spin_lock_irqsave(&tty->lock);
    size_t sent = 0;
    int64_t result = flush_lf(tty);
    while (sent < length && result == 0) {
        if (bytes[sent] == '\n' && !tty->previous_cr) {
            int64_t written = tty->transport->transmit(tty->context, "\r", 1);
            if (written != 1) {
                result = written < 0 ? written : -COS_EAGAIN;
                break;
            }
            ++sent;
            tty->pending_lf = true;
            result = flush_lf(tty);
            continue;
        }
        size_t end = sent + 1;
        while (end < length && (bytes[end] != '\n' || bytes[end - 1] == '\r')) {
            ++end;
        }
        int64_t written = tty->transport->transmit(tty->context, bytes + sent, end - sent);
        if (written <= 0) {
            result = written < 0 ? written : -COS_EAGAIN;
        } else {
            sent += (size_t)written;
            tty->previous_cr = bytes[sent - 1] == '\r';
            if (sent != end) {
                break;
            }
        }
    }
    spin_unlock_irqrestore(&tty->lock, enabled);
    return sent != 0 ? (int64_t)sent : result;
}

static uint16_t tty_poll(void *object)
{
    struct tty *tty = object;
    bool enabled = spin_lock_irqsave(&tty->lock);
    receive(tty);
    uint16_t ready = tty->transport->status(tty->context) & (COS_POLLOUT | COS_POLLERR | COS_POLLHUP);
    if ((ready & COS_POLLOUT) != 0 && flush_lf(tty) != 0) {
        ready &= ~COS_POLLOUT;
    }
    if (tty->count != 0) {
        ready |= COS_POLLIN;
    }
    spin_unlock_irqrestore(&tty->lock, enabled);
    return ready;
}

void tty_reset(struct tty *tty)
{
    bool enabled = spin_lock_irqsave(&tty->lock);
    tty->head = 0;
    tty->count = 0;
    tty->previous_cr = false;
    tty->pending_lf = false;
    spin_unlock_irqrestore(&tty->lock, enabled);
}

const struct file_ops tty_file_ops = {
    .read = tty_read, .write = tty_write, .poll = tty_poll,
};

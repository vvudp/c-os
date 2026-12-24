#ifndef COS_TTY_H
#define COS_TTY_H

#include <cos/vfs.h>

#define TTY_RX_CAPACITY 512U

/* Transport callbacks are nonblocking and run under the TTY lock with IRQs
 * masked. They return a byte count bounded by length, or a negative error.
 * Status uses the COS_POLL* bits. Context outlives the attached terminal. */
struct tty_transport {
    int64_t (*receive)(void *context, void *buffer, size_t length);
    int64_t (*transmit)(void *context, const void *buffer, size_t length);
    uint16_t (*status)(void *context);
};

struct tty {
    struct spinlock lock;
    const struct tty_transport *transport;
    void *context;
    size_t head;
    size_t count;
    bool previous_cr;
    bool pending_lf;
    uint8_t input[TTY_RX_CAPACITY];
};

/* Initialize the transport and context before publishing the TTY. */
extern const struct file_ops tty_file_ops;
void tty_reset(struct tty *tty);

#endif

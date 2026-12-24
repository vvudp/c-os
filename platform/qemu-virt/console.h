#ifndef COS_VIRT_CONSOLE_H
#define COS_VIRT_CONSOLE_H

#include <cos/vfs.h>

/* Polled console adapter for devfs. The UART setup remains platform-owned. */
extern const struct file_ops qemu_console_ops;

#endif

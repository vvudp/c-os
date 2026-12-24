#ifndef COS_VIRT_CONSOLE_H
#define COS_VIRT_CONSOLE_H

#include <cos/tty.h>

/* Polled console adapter for devfs. The UART setup remains platform-owned. */
bool qemu_virt_console_start(void);
void qemu_virt_console_stop(void);
extern struct tty qemu_console_tty;

#endif

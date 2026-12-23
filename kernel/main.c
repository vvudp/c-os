#include <cos/kernel.h>

#include <cos/early_console.h>
#include <stdint.h>

/* Volatile forces a real load so the boot check observes what assembly cleared. */
static volatile uint32_t boot_bss_probe;

bool kernel_main(void)
{
    if (!early_console_write("BOOT:ENTRY\n")) {
        return false;
    }

    if (boot_bss_probe != 0) {
        early_console_write("BOOT:FAIL BSS is not zero\n");
        return false;
    }

    return early_console_write("C-OS: C kernel entered, BSS is zero\n");
}

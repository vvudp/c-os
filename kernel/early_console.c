#include <cos/early_console.h>

#include <stddef.h>

void early_console_write_hex(const char *label, uintptr_t value)
{
    static const char hex[] = "0123456789abcdef";
    char line[2 + 2 * sizeof(value) + 2] = "0x";

    for (size_t end = sizeof(line) - 2; end > 2; --end) {
        line[end - 1] = hex[value & 0xf];
        value >>= 4;
    }
    line[sizeof(line) - 2] = '\n';

    early_console_write(label);
    early_console_write(line);
}

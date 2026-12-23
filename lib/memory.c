#include <cos/memory.h>

#include <stdint.h>

void *memcpy(void *restrict destination, const void *restrict source, size_t count)
{
    unsigned char *out = destination;
    const unsigned char *in = source;

    for (size_t index = 0; index < count; ++index) {
        out[index] = in[index];
    }

    return destination;
}

void *memmove(void *destination, const void *source, size_t count)
{
    unsigned char *out = destination;
    const unsigned char *in = source;
    uintptr_t out_address = (uintptr_t)out;
    uintptr_t in_address = (uintptr_t)in;

    if (out_address > in_address && out_address - in_address < count) {
        while (count != 0) {
            --count;
            out[count] = in[count];
        }
    } else {
        for (size_t index = 0; index < count; ++index) {
            out[index] = in[index];
        }
    }

    return destination;
}

void *memset(void *destination, int value, size_t count)
{
    unsigned char *out = destination;

    for (size_t index = 0; index < count; ++index) {
        out[index] = (unsigned char)value;
    }

    return destination;
}

int memcmp(const void *left, const void *right, size_t count)
{
    const unsigned char *lhs = left;
    const unsigned char *rhs = right;

    for (size_t index = 0; index < count; ++index) {
        if (lhs[index] != rhs[index]) {
            return lhs[index] - rhs[index];
        }
    }

    return 0;
}

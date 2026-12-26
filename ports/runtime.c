/* Small integer-only library linked into programs by /bin/cc. */
#include <coslib.h>
#include <cos/syscall.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>

_Noreturn void exit(int status)
{
    _exit(status & 255);
}

/* One private mapping per allocation. Return a 16-byte aligned pointer and
 * retain the original length for free. The caller exclusively owns it. */
void *malloc(size_t size)
{
    if (size > SIZE_MAX - 16) {
        return NULL;
    }
    unsigned char *base = mmap(NULL, size + 16, COS_PROT_READ | COS_PROT_WRITE,
                               COS_MAP_PRIVATE | COS_MAP_ANONYMOUS, -1, 0);
    if (base == (void *)-1) {
        return NULL;
    }
    *(size_t *)base = size + 16;
    return base + 16;
}

void free(void *ptr)
{
    if (ptr) {
        unsigned char *base = (unsigned char *)ptr - 16;
        munmap(base, *(size_t *)base);
    }
}

int putchar(int c)
{
    unsigned char byte = c;
    return write(1, &byte, 1) == 1 ? byte : -1;
}

static int emit(const char *s, size_t n, int count)
{
    if (n > (size_t)(INT_MAX - count)) {
        return -1;
    }
    while (n) {
        long done = write(1, s, n > COS_WRITE_MAX ? COS_WRITE_MAX : n);
        if (done <= 0) {
            return -1;
        }
        count += done;
        s += done;
        n -= done;
    }
    return count;
}

int printf(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int count = 0;
    while (*format && count >= 0) {
        const char *start = format;
        while (*format && *format != '%') {
            ++format;
        }
        if (format != start) {
            count = emit(start, format - start, count);
            continue;
        }
        ++format;
        int wide = *format == 'l' || *format == 'z';
        if (wide) {
            ++format;
        }
        char spec = *format;
        if (spec == 's' && !wide) {
            const char *s = va_arg(ap, const char *);
            count = emit(s, strlen(s), count);
        } else if ((spec == 'c' || spec == '%') && !wide) {
            char c = spec == 'c' ? va_arg(ap, int) : '%';
            count = emit(&c, 1, count);
        } else if (spec == 'd' || spec == 'i' || spec == 'u' || spec == 'x') {
            int sign = spec == 'd' || spec == 'i';
            unsigned long value;
            int negative = 0;
            if (sign) {
                long v = wide ? va_arg(ap, long) : va_arg(ap, int);
                negative = v < 0;
                value = negative ? 0UL - (unsigned long)v : (unsigned long)v;
            } else {
                value = wide ? va_arg(ap, unsigned long) : va_arg(ap, unsigned int);
            }
            unsigned int base = spec == 'x' ? 16 : 10;
            char digits[3 * sizeof(value) + 1];
            char *end = digits + sizeof(digits);
            char *p = end;
            do {
                *--p = "0123456789abcdef"[value % base];
                value /= base;
            } while (value);
            if (negative) {
                *--p = '-';
            }
            count = emit(p, end - p, count);
        } else {
            count = -1;
            break;
        }
        ++format;
    }
    va_end(ap);
    return count;
}

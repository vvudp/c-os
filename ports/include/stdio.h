#ifndef COS_STDIO_H
#define COS_STDIO_H
#include <stddef.h>
#define EOF (-1)
int putchar(int c);
int puts(const char *s);
int printf(const char *format, ...);
#endif

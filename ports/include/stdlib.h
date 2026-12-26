#ifndef COS_STDLIB_H
#define COS_STDLIB_H
#include <stddef.h>
#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
void *malloc(size_t size);
void free(void *p);
_Noreturn void exit(int status);
#endif

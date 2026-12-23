#ifndef COS_MEMORY_H
#define COS_MEMORY_H

#include <stddef.h>

/*
 * Callers keep ownership and supply valid ranges covering count bytes.
 * memcpy requires disjoint ranges. memmove supports overlap. No allocation.
 * Concurrent callers must synchronize writes that overlap other accesses.
 */
void *memcpy(void *restrict destination, const void *restrict source, size_t count);
void *memmove(void *destination, const void *source, size_t count);
void *memset(void *destination, int value, size_t count);
int memcmp(const void *left, const void *right, size_t count);

#endif

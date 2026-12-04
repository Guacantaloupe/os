#ifndef KERNEL_FREESTANDING_STDLIB_H
#define KERNEL_FREESTANDING_STDLIB_H

#include <stddef.h>

void *malloc(size_t size);
void free(void *ptr);
void abort(void);
long strtol(const char *text, char **endptr, int base);

#endif

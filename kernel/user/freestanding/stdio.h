#ifndef KERNEL_USER_FREESTANDING_STDIO_H
#define KERNEL_USER_FREESTANDING_STDIO_H

#include <stddef.h>

int printf(const char *format, ...);
int snprintf(char *buffer, size_t size, const char *format, ...);

#endif

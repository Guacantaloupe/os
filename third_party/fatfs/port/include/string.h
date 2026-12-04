#ifndef FATFS_KERNEL_STRING_H
#define FATFS_KERNEL_STRING_H

/* Reuse the kernel's freestanding memory/string primitives for FatFs. */
#include "../../../../kernel/src/string.h"

char *strchr(const char *s, int c);

#endif

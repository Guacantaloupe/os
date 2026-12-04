#ifndef KERNEL_LWEXT4_PORT_H
#define KERNEL_LWEXT4_PORT_H

#include <stddef.h>

void *ext4_user_malloc(size_t size);
void *ext4_user_calloc(size_t count, size_t size);
void ext4_user_free(void *ptr);

#endif

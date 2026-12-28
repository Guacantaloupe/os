#ifndef KERNEL_LINUX_USER_COPY_H
#define KERNEL_LINUX_USER_COPY_H

#include <stdint.h>

struct thread;

/* Bounded Linux-user copy helpers for trusted kernel device services. They
 * validate the target range exactly like the Linux syscall layer. */
int os_linux_copy_from_user(struct thread *thread, uint64_t source,
                            void *dest, uint64_t length);
int os_linux_copy_to_user(struct thread *thread, uint64_t dest,
                          const void *source, uint64_t length);

#endif

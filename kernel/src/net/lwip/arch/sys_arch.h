#ifndef KERNEL_LWIP_SYS_ARCH_H
#define KERNEL_LWIP_SYS_ARCH_H

#include <stdint.h>

struct lwip_sys_sem;
struct lwip_sys_mutex;
struct lwip_sys_mbox;
struct thread;

typedef struct lwip_sys_sem *sys_sem_t;
typedef struct lwip_sys_mutex *sys_mutex_t;
typedef struct lwip_sys_mbox *sys_mbox_t;
typedef struct thread *sys_thread_t;

#endif

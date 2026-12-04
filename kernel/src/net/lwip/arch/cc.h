#ifndef KERNEL_LWIP_ARCH_CC_H
#define KERNEL_LWIP_ARCH_CC_H

#include <stddef.h>
#include <stdint.h>

#define BYTE_ORDER LITTLE_ENDIAN
#define LWIP_PLATFORM_DIAG(message) ((void)0)
#define LWIP_PLATFORM_ASSERT(message) do { (void)(message); __builtin_trap(); } while (0)
#define LWIP_NO_INTTYPES_H 1
#define X8_F "02x"
#define U16_F "u"
#define S16_F "d"
#define X16_F "x"
#define U32_F "u"
#define S32_F "d"
#define X32_F "x"
#define SZT_F "lu"
#define LWIP_NO_LIMITS_H 1
#define INT_MAX 2147483647
#define LWIP_NO_UNISTD_H 1
#define LWIP_NO_CTYPE_H 1
typedef uintptr_t sys_prot_t;

int *lwip_errno_location(void);
#define errno (*lwip_errno_location())
uint32_t lwip_random(void);
#define LWIP_RAND() lwip_random()

#endif

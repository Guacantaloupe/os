/* SPDX-License-Identifier: (GPL-2.0-or-later OR BSD-2-Clause) */
#ifndef LIBFDT_ENV_H
#define LIBFDT_ENV_H
/*
 * libfdt - Flat Device Tree manipulation
 * Copyright (C) 2006 David Gibson, IBM Corporation.
 * Copyright 2012 Kim Phillips, Freescale Semiconductor.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <limits.h>

#ifdef LIBFDT_FREESTANDING
/* Kernel port: libfdt uses only these byte/string primitives. */
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int value, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
static inline size_t strnlen(const char *s, size_t maxlen)
{
	size_t len = 0;
	while (len < maxlen && s[len])
		++len;
	return len;
}
static inline char *strrchr(const char *s, int value)
{
	const char *last = NULL;
	unsigned char target = (unsigned char)value;
	do {
		if ((unsigned char)*s == target)
			last = s;
	} while (*s++);
	return (char *)last;
}
static inline void *memchr(const void *ptr, int value, size_t n)
{
	const unsigned char *bytes = ptr;
	for (size_t i = 0; i < n; ++i) {
		if (bytes[i] == (unsigned char)value)
			return (void *)(bytes + i);
	}
	return NULL;
}
/* libfdt uses strtoul only for base-10 overlay fixup offsets. */
static inline unsigned long strtoul(const char *text, char **endptr, int base)
{
	unsigned long value = 0;
	const char *cursor = text;
	if (base != 10) {
		if (endptr)
			*endptr = (char *)text;
		return 0;
	}
	while (*cursor >= '0' && *cursor <= '9') {
		unsigned long digit = (unsigned long)(*cursor - '0');
		if (value > (ULONG_MAX - digit) / 10)
			value = ULONG_MAX;
		else if (value != ULONG_MAX)
			value = value * 10 + digit;
		++cursor;
	}
	if (endptr)
		*endptr = (char *)(cursor == text ? text : cursor);
	return value;
}
#else
#include <stdlib.h>
#include <string.h>
#endif

#ifdef __CHECKER__
#define FDT_FORCE __attribute__((force))
#define FDT_BITWISE __attribute__((bitwise))
#else
#define FDT_FORCE
#define FDT_BITWISE
#endif

typedef uint16_t FDT_BITWISE fdt16_t;
typedef uint32_t FDT_BITWISE fdt32_t;
typedef uint64_t FDT_BITWISE fdt64_t;

#define EXTRACT_BYTE(x, n)	((unsigned long long)((uint8_t *)&x)[n])
#define CPU_TO_FDT16(x) ((EXTRACT_BYTE(x, 0) << 8) | EXTRACT_BYTE(x, 1))
#define CPU_TO_FDT32(x) ((EXTRACT_BYTE(x, 0) << 24) | (EXTRACT_BYTE(x, 1) << 16) | \
			 (EXTRACT_BYTE(x, 2) << 8) | EXTRACT_BYTE(x, 3))
#define CPU_TO_FDT64(x) ((EXTRACT_BYTE(x, 0) << 56) | (EXTRACT_BYTE(x, 1) << 48) | \
			 (EXTRACT_BYTE(x, 2) << 40) | (EXTRACT_BYTE(x, 3) << 32) | \
			 (EXTRACT_BYTE(x, 4) << 24) | (EXTRACT_BYTE(x, 5) << 16) | \
			 (EXTRACT_BYTE(x, 6) << 8) | EXTRACT_BYTE(x, 7))

static inline uint16_t fdt16_to_cpu(fdt16_t x)
{
	return (FDT_FORCE uint16_t)CPU_TO_FDT16(x);
}
static inline fdt16_t cpu_to_fdt16(uint16_t x)
{
	return (FDT_FORCE fdt16_t)CPU_TO_FDT16(x);
}

static inline uint32_t fdt32_to_cpu(fdt32_t x)
{
	return (FDT_FORCE uint32_t)CPU_TO_FDT32(x);
}
static inline fdt32_t cpu_to_fdt32(uint32_t x)
{
	return (FDT_FORCE fdt32_t)CPU_TO_FDT32(x);
}

static inline uint64_t fdt64_to_cpu(fdt64_t x)
{
	return (FDT_FORCE uint64_t)CPU_TO_FDT64(x);
}
static inline fdt64_t cpu_to_fdt64(uint64_t x)
{
	return (FDT_FORCE fdt64_t)CPU_TO_FDT64(x);
}
#undef CPU_TO_FDT64
#undef CPU_TO_FDT32
#undef CPU_TO_FDT16
#undef EXTRACT_BYTE

#endif /* LIBFDT_ENV_H */


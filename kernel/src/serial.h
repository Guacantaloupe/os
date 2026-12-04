#ifndef KERNEL_SERIAL_H
#define KERNEL_SERIAL_H

#include <stdint.h>

void serial_init(void);
void serial_putc(char c);
#if defined(__x86_64__)
int serial_try_putc(char c);
#endif
void serial_write(const char *s);

#if defined(__aarch64__)
int serial_set_mmio_region(uint64_t phys, uint64_t size);
int serial_set_aux_mmio_region(uint64_t phys, uint64_t size);
int serial_init_aux(void);
int serial_aux_available(void);
int serial_try_getc(char *out);
int serial_aux_try_getc(char *out);
#endif

#endif

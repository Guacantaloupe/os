#ifndef KERNEL_DISPLAY_FRAMEBUFFER_H
#define KERNEL_DISPLAY_FRAMEBUFFER_H

#include <stdint.h>

#include "../../limine.h"

struct memobj;

typedef struct {
    volatile uint32_t *pixels;
    uint64_t width;
    uint64_t height;
    uint64_t pitch_pixels;
    uint64_t phys_page_base;
    uint64_t mapping_pages;
    uint64_t mapping_offset;
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint8_t red_size;
    uint8_t green_size;
    uint8_t blue_size;
    uint8_t red_shift;
    uint8_t green_shift;
    uint8_t blue_shift;
} framebuffer_surface_t;

/* Reserve firmware-provided framebuffer pages before ordinary PMM allocation. */
int framebuffer_reserve_boot_response(
    const struct limine_framebuffer_response *response);
/* Emit the result of early reservation after the serial console is ready. */
void framebuffer_report_boot_reservation(void);
/* Validates and maps the bootloader's RGB framebuffer without changing mode. */
int framebuffer_init(const struct limine_framebuffer_response *response);
const framebuffer_surface_t *framebuffer_get_surface(void);
/* Kernel-owned backing object used when granting bounded user display access. */
struct memobj *framebuffer_get_memobj(void);
int framebuffer_put_pixel(uint64_t x, uint64_t y, uint8_t red, uint8_t green,
                          uint8_t blue);
int framebuffer_fill_rect(uint64_t x, uint64_t y, uint64_t width,
                          uint64_t height, uint8_t red, uint8_t green,
                          uint8_t blue);
/* Copy one checked row from kernel memory to the boot framebuffer. */
int framebuffer_present_row(uint64_t y, const uint32_t *pixels,
                            uint64_t width);

#endif

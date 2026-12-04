#ifndef KERNEL_USER_DISPLAY_SURFACE_H
#define KERNEL_USER_DISPLAY_SURFACE_H

#include <stdint.h>

#include "../include/abi/syscall.h"

#define DISPLAY_SURFACE_PAGE_SIZE 4096ULL

typedef struct {
    uint64_t framebuffer_cap;
    uint64_t mapping_base;
    uint64_t width;
    uint64_t height;
    uint64_t pitch_bytes;
    uint64_t mapping_pages;
    uint64_t mapping_offset;
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint8_t red_shift;
    uint8_t green_shift;
    uint8_t blue_shift;
    uint8_t red_bits;
    uint8_t green_bits;
    uint8_t blue_bits;
    volatile uint32_t *pixels;
} display_surface_t;

static inline int display_surface_channel(uint32_t mask, uint8_t *shift_out,
                                          uint8_t *bits_out) {
    if (!mask || !shift_out || !bits_out) return -1;
    uint8_t shift = 0;
    while (!(mask & 1U)) {
        mask >>= 1;
        ++shift;
    }
    uint8_t bits = 0;
    while (mask & 1U) {
        mask >>= 1;
        ++bits;
    }
    if (mask || !bits) return -1;
    *shift_out = shift;
    *bits_out = bits;
    return 0;
}

static inline int display_surface_open(display_surface_t *surface,
                                       uint64_t framebuffer_cap,
                                       uint64_t mapping_base) {
    if (!surface || mapping_base < DISPLAY_SURFACE_PAGE_SIZE ||
        (mapping_base & (DISPLAY_SURFACE_PAGE_SIZE - 1U))) return -1;
    kernel_display_info_t info = {0};
    if (syscall2(SYS_DISPLAY_INFO, framebuffer_cap, (uint64_t)&info) != 0 ||
        info.size != sizeof(info) || !info.width || !info.height ||
        !info.mapping_pages || info.mapping_offset >= DISPLAY_SURFACE_PAGE_SIZE ||
        info.width > UINT64_MAX / sizeof(uint32_t) ||
        info.pitch_bytes < info.width * sizeof(uint32_t) ||
        (info.pitch_bytes & (sizeof(uint32_t) - 1U)) ||
        info.height > UINT64_MAX / info.pitch_bytes ||
        info.mapping_pages > UINT64_MAX / DISPLAY_SURFACE_PAGE_SIZE ||
        mapping_base > UINT64_MAX -
                           info.mapping_pages * DISPLAY_SURFACE_PAGE_SIZE)
        return -1;
    uint64_t visible_bytes = info.pitch_bytes * info.height;
    uint64_t mapped_bytes = info.mapping_pages * DISPLAY_SURFACE_PAGE_SIZE;
    if (info.mapping_offset > mapped_bytes ||
        visible_bytes > mapped_bytes - info.mapping_offset ||
        !info.red_mask || !info.green_mask || !info.blue_mask ||
        (info.red_mask & info.green_mask) ||
        (info.red_mask & info.blue_mask) ||
        (info.green_mask & info.blue_mask)) return -1;

    display_surface_t candidate = {
        .framebuffer_cap = framebuffer_cap,
        .mapping_base = mapping_base,
        .width = info.width,
        .height = info.height,
        .pitch_bytes = info.pitch_bytes,
        .mapping_pages = info.mapping_pages,
        .mapping_offset = info.mapping_offset,
        .red_mask = info.red_mask,
        .green_mask = info.green_mask,
        .blue_mask = info.blue_mask,
    };
    if (display_surface_channel(candidate.red_mask, &candidate.red_shift,
                                &candidate.red_bits) != 0 ||
        display_surface_channel(candidate.green_mask, &candidate.green_shift,
                                &candidate.green_bits) != 0 ||
        display_surface_channel(candidate.blue_mask, &candidate.blue_shift,
                                &candidate.blue_bits) != 0)
        return -1;
    if (syscall3(SYS_MEMOBJ_MAP, framebuffer_cap, mapping_base,
                 MEMOBJ_MAP_WRITE) != 0) return -1;
    candidate.pixels = (volatile uint32_t *)(uintptr_t)(mapping_base +
                                                        info.mapping_offset);
    *surface = candidate;
    return 0;
}

static inline int display_surface_close(display_surface_t *surface) {
    if (!surface || !surface->pixels) return -1;
    if (syscall2(SYS_MEMOBJ_UNMAP, surface->framebuffer_cap,
                 surface->mapping_base) != 0) return -1;
    *surface = (display_surface_t){0};
    return 0;
}

static inline uint32_t display_surface_pack_channel(uint8_t value,
                                                    uint8_t bits,
                                                    uint8_t shift) {
    /* A valid non-overlapping RGB mask can still contain a channel wider
     * than eight bits (for example, a 30-bit channel alongside two 1-bit
     * channels). Scale in 64 bits so that the rounding multiply cannot wrap. */
    uint64_t maximum = (1ULL << bits) - 1ULL;
    uint64_t scaled = ((uint64_t)value * maximum + 127ULL) / 255ULL;
    return (uint32_t)(scaled << shift);
}

static inline uint32_t display_surface_pack_rgb(const display_surface_t *surface,
                                                uint8_t red, uint8_t green,
                                                uint8_t blue) {
    return display_surface_pack_channel(red, surface->red_bits,
                                        surface->red_shift) |
           display_surface_pack_channel(green, surface->green_bits,
                                        surface->green_shift) |
           display_surface_pack_channel(blue, surface->blue_bits,
                                        surface->blue_shift);
}

static inline int display_surface_put_pixel(display_surface_t *surface,
                                            uint64_t x, uint64_t y,
                                            uint8_t red, uint8_t green,
                                            uint8_t blue) {
    if (!surface || !surface->pixels || x >= surface->width ||
        y >= surface->height) return -1;
    uint64_t pitch_pixels = surface->pitch_bytes / sizeof(uint32_t);
    surface->pixels[y * pitch_pixels + x] =
        display_surface_pack_rgb(surface, red, green, blue);
    return 0;
}

static inline int display_surface_fill_rect(display_surface_t *surface,
                                            uint64_t x, uint64_t y,
                                            uint64_t width, uint64_t height,
                                            uint8_t red, uint8_t green,
                                            uint8_t blue) {
    if (!surface || !surface->pixels || x > surface->width ||
        y > surface->height) return -1;
    if (!width || !height || x == surface->width || y == surface->height)
        return 0;
    if (width > surface->width - x) width = surface->width - x;
    if (height > surface->height - y) height = surface->height - y;
    uint32_t pixel = display_surface_pack_rgb(surface, red, green, blue);
    uint64_t pitch_pixels = surface->pitch_bytes / sizeof(uint32_t);
    for (uint64_t row = 0; row < height; ++row) {
        volatile uint32_t *line = surface->pixels +
            (y + row) * pitch_pixels + x;
        for (uint64_t column = 0; column < width; ++column)
            line[column] = pixel;
    }
    return 0;
}

#endif

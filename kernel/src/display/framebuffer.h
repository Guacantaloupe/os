#ifndef KERNEL_DISPLAY_FRAMEBUFFER_H
#define KERNEL_DISPLAY_FRAMEBUFFER_H

#include <stdint.h>

#include "../../limine.h"

struct memobj;

/* Quiesce has two phases: begin closes writer and mapping admission; status is
 * a pure writer-count query; complete (task context, without sched_lock held)
 * revokes tracked user mappings after writers drain. status returns 0 when
 * writers are drained, 1 while writers remain, or -1 for a stale generation.
 * complete returns 0 only after every tracked mapping was revoked, 1 while
 * writers remain, or -1 on failure (the framebuffer stays quiesced). resume
 * accepts only the current generation after successful complete and with no
 * active writer or user mapping remaining. This still does not prove
 * ownership/cessation of firmware display-engine scanout. */
int framebuffer_writer_enter(void);
void framebuffer_writer_leave(void);
int framebuffer_begin_quiesce(uint64_t *generation_out);
int framebuffer_quiesce_status(uint64_t generation);
int framebuffer_complete_quiesce(uint64_t generation);
int framebuffer_resume(uint64_t generation);

typedef struct {
    volatile uint32_t *pixels;
    uint64_t width;
    uint64_t height;
    uint64_t pitch_pixels;
    uint64_t phys_page_base;
    uint64_t mapping_pages;
    uint64_t mapping_offset;
    /* Exact Limine-described scanout memory range, excluding page padding. */
    uint64_t phys_base;
    uint64_t byte_size;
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
/* Return the validated physical [base, base + byte_size) range from the
 * accepted Limine framebuffer descriptor. This identifies memory only; it
 * does not identify the display controller or transfer display ownership. */
int framebuffer_get_physical_range(uint64_t *base_out,
                                   uint64_t *byte_size_out);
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
/* Internal form for a caller that already holds one writer admission across
 * a larger operation, such as a full multi-row DISPLAY_PRESENT. */
int framebuffer_present_row_held(uint64_t y, const uint32_t *pixels,
                                 uint64_t width);
int framebuffer_present_span_held(uint64_t x, uint64_t y,
                                  const uint32_t *pixels, uint64_t width);

#endif

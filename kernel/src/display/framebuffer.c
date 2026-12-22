#include "framebuffer.h"

#include <stddef.h>
#include <stdint.h>

#include "../kprintf.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../obj/memobj.h"
#include "../sync.h"
#include "../sched/sched.h"

#define FRAMEBUFFER_COUNT_MAX 16U
#define FRAMEBUFFER_DIMENSION_MAX 16384U
#define FRAMEBUFFER_BYTES_MAX (256ULL * 1024ULL * 1024ULL)

static framebuffer_surface_t surface;
static memobj_t *surface_memobj;
static int surface_ready;
static spinlock_t writer_state_lock = SPINLOCK_INIT;
static uint32_t active_writers;
static uint64_t writer_generation;
static uint64_t writer_revoke_complete_generation;
static uint8_t writer_quiescing;
static int boot_reservation_count;
static int boot_kernel_only_reservation_count;
static int boot_reservation_failure;
static uint64_t boot_reservation_failure_base;
static uint64_t boot_reservation_failure_bytes;

static uint64_t framebuffer_next_generation(uint64_t generation) {
    generation++;
    if (!generation) generation++;
    return generation;
}

int framebuffer_writer_enter(void) {
    uint64_t flags = spin_lock_irqsave(&writer_state_lock);
    if (!surface_ready || writer_quiescing ||
        active_writers == UINT32_MAX) {
        spin_unlock_irqrestore(&writer_state_lock, flags);
        return -1;
    }
    active_writers++;
    spin_unlock_irqrestore(&writer_state_lock, flags);
    return 0;
}

void framebuffer_writer_leave(void) {
    uint64_t flags = spin_lock_irqsave(&writer_state_lock);
    if (!active_writers) kpanic("framebuffer writer count underflow");
    active_writers--;
    spin_unlock_irqrestore(&writer_state_lock, flags);
}

int framebuffer_begin_quiesce(uint64_t *generation_out) {
    if (!generation_out) return -1;
    uint64_t flags = spin_lock_irqsave(&writer_state_lock);
    if (!surface_ready) {
        spin_unlock_irqrestore(&writer_state_lock, flags);
        return -1;
    }
    if (!writer_quiescing) {
        writer_generation =
            framebuffer_next_generation(writer_generation);
        writer_revoke_complete_generation = 0;
        writer_quiescing = 1U;
    }
    *generation_out = writer_generation;
    int block_result = memobj_block_user_mappings(surface_memobj);
    spin_unlock_irqrestore(&writer_state_lock, flags);
    return block_result;
}

int framebuffer_quiesce_status(uint64_t generation) {
    if (!generation) return -1;
    uint64_t flags = spin_lock_irqsave(&writer_state_lock);
    if (!surface_ready || !writer_quiescing ||
        generation != writer_generation) {
        spin_unlock_irqrestore(&writer_state_lock, flags);
        return -1;
    }
    int result = active_writers ? 1 : 0;
    spin_unlock_irqrestore(&writer_state_lock, flags);
    return result;
}

int framebuffer_complete_quiesce(uint64_t generation) {
    if (!generation) return -1;
    uint64_t flags = spin_lock_irqsave(&writer_state_lock);
    if (!surface_ready || !writer_quiescing ||
        generation != writer_generation) {
        spin_unlock_irqrestore(&writer_state_lock, flags);
        return -1;
    }
    if (active_writers) {
        spin_unlock_irqrestore(&writer_state_lock, flags);
        return 1;
    }
    memobj_t *mo = surface_memobj;
    spin_unlock_irqrestore(&writer_state_lock, flags);

    sched_lock();
    flags = spin_lock_irqsave(&writer_state_lock);
    int valid = surface_ready && writer_quiescing &&
                generation == writer_generation;
    int pending = active_writers != 0;
    spin_unlock_irqrestore(&writer_state_lock, flags);
    if (!valid || pending) {
        sched_unlock();
        return pending ? 1 : -1;
    }
    int result = mo ? memobj_revoke_all_user_mappings_locked(mo) : -1;
    if (result == 0) {
        flags = spin_lock_irqsave(&writer_state_lock);
        if (!surface_ready || !writer_quiescing ||
            generation != writer_generation || active_writers) {
            result = -1;
        } else {
            writer_revoke_complete_generation = generation;
        }
        spin_unlock_irqrestore(&writer_state_lock, flags);
    }
    sched_unlock();
    return result;
}

int framebuffer_resume(uint64_t generation) {
    if (!generation) return -1;
    sched_lock();
    uint64_t flags = spin_lock_irqsave(&writer_state_lock);
    if (!surface_ready || !writer_quiescing ||
        generation != writer_generation || active_writers ||
        writer_revoke_complete_generation != generation) {
        spin_unlock_irqrestore(&writer_state_lock, flags);
        sched_unlock();
        return -1;
    }
    if (memobj_unblock_user_mappings(surface_memobj) != 0) {
        spin_unlock_irqrestore(&writer_state_lock, flags);
        sched_unlock();
        return -1;
    }
    writer_quiescing = 0U;
    writer_generation = framebuffer_next_generation(writer_generation);
    spin_unlock_irqrestore(&writer_state_lock, flags);
    sched_unlock();
    return 0;
}

void framebuffer_report_boot_reservation(void) {
    kprintf("display: reserved %d boot framebuffer range(s) before allocation\n",
            boot_reservation_count);
    if (boot_kernel_only_reservation_count)
        kprintf("display: %d partial-page framebuffer range(s) reserved for kernel-only presentation\n",
                boot_kernel_only_reservation_count);
    if (boot_reservation_failure)
        kprintf("display: early framebuffer reservation failed code=%d range=%lx+%lu\n",
                boot_reservation_failure, boot_reservation_failure_base,
                boot_reservation_failure_bytes);
    if (boot_reservation_failure == PMM_FRAMEBUFFER_REGISTER_MEMMAP &&
        boot_reservation_failure_bytes &&
        !(boot_reservation_failure_bytes & (PAGE_SIZE - 1U)))
        pmm_log_framebuffer_memmap(
            boot_reservation_failure_base,
            boot_reservation_failure_bytes / PAGE_SIZE);
}

static uint32_t channel_mask(uint8_t size, uint8_t shift) {
    if (!size || size > 8 || shift >= 32 || size > 32 - shift) return 0;
    return ((1U << size) - 1U) << shift;
}

static int framebuffer_descriptor_bytes(
    const struct limine_framebuffer *framebuffer, uint64_t *bytes_out) {
    if (!framebuffer || !bytes_out || !framebuffer->address ||
        framebuffer->memory_model != LIMINE_FRAMEBUFFER_RGB ||
        framebuffer->bpp != 32 || !framebuffer->width ||
        !framebuffer->height ||
        framebuffer->width > FRAMEBUFFER_DIMENSION_MAX ||
        framebuffer->height > FRAMEBUFFER_DIMENSION_MAX ||
        (framebuffer->pitch & 3U) ||
        framebuffer->pitch < framebuffer->width * 4U ||
        framebuffer->pitch > FRAMEBUFFER_BYTES_MAX ||
        framebuffer->height > FRAMEBUFFER_BYTES_MAX / framebuffer->pitch)
        return 0;
    uint32_t red = channel_mask(framebuffer->red_mask_size,
                                framebuffer->red_mask_shift);
    uint32_t green = channel_mask(framebuffer->green_mask_size,
                                  framebuffer->green_mask_shift);
    uint32_t blue = channel_mask(framebuffer->blue_mask_size,
                                 framebuffer->blue_mask_shift);
    if (!red || !green || !blue || (red & green) || (red & blue) ||
        (green & blue)) return 0;
    *bytes_out = framebuffer->pitch * framebuffer->height;
    return 1;
}

int framebuffer_reserve_boot_response(
    const struct limine_framebuffer_response *response) {
    boot_reservation_count = 0;
    boot_kernel_only_reservation_count = 0;
    boot_reservation_failure = 0;
    boot_reservation_failure_base = 0;
    boot_reservation_failure_bytes = 0;
    if (!response || !response->framebuffers ||
        !response->framebuffer_count ||
        response->framebuffer_count > FRAMEBUFFER_COUNT_MAX) {
        boot_reservation_failure = PMM_FRAMEBUFFER_REGISTER_INVALID;
        return 0;
    }
    for (uint64_t i = 0; i < response->framebuffer_count; ++i) {
        const struct limine_framebuffer *framebuffer =
            response->framebuffers[i];
        uint64_t bytes = 0;
        if (!framebuffer_descriptor_bytes(framebuffer, &bytes)) {
            boot_reservation_failure = PMM_FRAMEBUFFER_REGISTER_INVALID;
            continue;
        }
        uint64_t address = (uint64_t)(uintptr_t)framebuffer->address;
        uint64_t physical = 0;
        if ((address & 3U) || bytes > UINTPTR_MAX ||
            address > UINTPTR_MAX - bytes ||
            pmm_hhdm_virt_to_phys(address, bytes, &physical) != 0 ||
            physical > UINT64_MAX - bytes ||
            physical + bytes > UINT64_MAX - (PAGE_SIZE - 1U)) {
            boot_reservation_failure = PMM_FRAMEBUFFER_REGISTER_INVALID;
            boot_reservation_failure_base = address;
            boot_reservation_failure_bytes = bytes;
            continue;
        }
        uint64_t first_page = physical & ~(PAGE_SIZE - 1U);
        uint64_t end_page = (physical + bytes + PAGE_SIZE - 1U) &
                             ~(PAGE_SIZE - 1U);
        if (end_page <= first_page) {
            boot_reservation_failure = PMM_FRAMEBUFFER_REGISTER_INVALID;
            boot_reservation_failure_base = first_page;
            boot_reservation_failure_bytes = bytes;
            continue;
        }
        int result = pmm_register_framebuffer_region(
            first_page, (end_page - first_page) / PAGE_SIZE);
        if (result == PMM_FRAMEBUFFER_REGISTER_MEMMAP) {
            result = pmm_register_kernel_framebuffer_region(
                first_page, (end_page - first_page) / PAGE_SIZE,
                physical, bytes);
            if (result == 0) boot_kernel_only_reservation_count++;
        }
        if (result == 0) {
            boot_reservation_count++;
        } else {
            boot_reservation_failure = result;
            boot_reservation_failure_base = first_page;
            boot_reservation_failure_bytes = end_page - first_page;
        }
    }
    return boot_reservation_count;
}

static int framebuffer_candidate(const struct limine_framebuffer *framebuffer,
                                 framebuffer_surface_t *out) {
    uint64_t bytes = 0;
    if (!out || !framebuffer_descriptor_bytes(framebuffer, &bytes)) {
        if (framebuffer)
            kprintf("display: rejected framebuffer descriptor addr=%lx model=%lu bpp=%lu size=%lu x %lu pitch=%lu masks=%lu/%lu/%lu shifts=%lu/%lu/%lu\n",
                    (uint64_t)(uintptr_t)framebuffer->address,
                    (uint64_t)framebuffer->memory_model,
                    (uint64_t)framebuffer->bpp, framebuffer->width,
                    framebuffer->height, framebuffer->pitch,
                    (uint64_t)framebuffer->red_mask_size,
                    (uint64_t)framebuffer->green_mask_size,
                    (uint64_t)framebuffer->blue_mask_size,
                    (uint64_t)framebuffer->red_mask_shift,
                    (uint64_t)framebuffer->green_mask_shift,
                    (uint64_t)framebuffer->blue_mask_shift);
        return 0;
    }

    uintptr_t address = (uintptr_t)framebuffer->address;
    if ((address & 3U) || bytes > UINTPTR_MAX || address > UINTPTR_MAX - bytes)
        return 0;
    uint64_t physical;
    if (pmm_hhdm_virt_to_phys(address, bytes, &physical) != 0 ||
        physical > UINT64_MAX - bytes ||
        physical + bytes > UINT64_MAX - (PAGE_SIZE - 1U)) {
        kprintf("display: framebuffer HHDM range %lx (%lu bytes) is invalid\n",
                (uint64_t)address, bytes);
        return 0;
    }
    uint64_t first_page = physical & ~(PAGE_SIZE - 1U);
    uint64_t end_page = (physical + bytes + PAGE_SIZE - 1U) &
                         ~(PAGE_SIZE - 1U);
    if (end_page <= first_page) return 0;
    uint64_t page_count = (end_page - first_page) / PAGE_SIZE;
    int user_mappable =
        pmm_phys_range_is_framebuffer(first_page, page_count);
    int kernel_presentable =
        pmm_phys_range_is_kernel_framebuffer(first_page, page_count,
                                              physical, bytes);
    if (!user_mappable && !kernel_presentable) {
        kprintf("display: framebuffer physical range %lx (%lu pages) is not classified for safe presentation\n",
                first_page, page_count);
        return 0;
    }
    uint64_t mapping = vmm_map_mmio_try(
        first_page, end_page - first_page);
    if (!mapping) {
        kprintf("display: unable to establish a kernel mapping for framebuffer range %lx+%lu\n",
                first_page, end_page - first_page);
        return 0;
    }

    uint32_t red = channel_mask(framebuffer->red_mask_size,
                                framebuffer->red_mask_shift);
    uint32_t green = channel_mask(framebuffer->green_mask_size,
                                  framebuffer->green_mask_shift);
    uint32_t blue = channel_mask(framebuffer->blue_mask_size,
                                 framebuffer->blue_mask_shift);

    *out = (framebuffer_surface_t){
        .pixels = (volatile uint32_t *)(uintptr_t)(mapping +
                                                   (physical - first_page)),
        .width = framebuffer->width,
        .height = framebuffer->height,
        .pitch_pixels = framebuffer->pitch / sizeof(uint32_t),
        .phys_page_base = first_page,
        .mapping_pages = (end_page - first_page) / PAGE_SIZE,
        .mapping_offset = physical - first_page,
        .phys_base = physical,
        .byte_size = bytes,
        .red_mask = red,
        .green_mask = green,
        .blue_mask = blue,
        .red_size = framebuffer->red_mask_size,
        .green_size = framebuffer->green_mask_size,
        .blue_size = framebuffer->blue_mask_size,
        .red_shift = framebuffer->red_mask_shift,
        .green_shift = framebuffer->green_mask_shift,
        .blue_shift = framebuffer->blue_mask_shift
    };
    return 1;
}

int framebuffer_init(const struct limine_framebuffer_response *response) {
    uint64_t flags = spin_lock_irqsave(&writer_state_lock);
    if (active_writers) {
        spin_unlock_irqrestore(&writer_state_lock, flags);
        return -1;
    }
    surface_ready = 0;
    surface_memobj = 0;
    writer_quiescing = 0U;
    writer_generation = framebuffer_next_generation(writer_generation);
    spin_unlock_irqrestore(&writer_state_lock, flags);
    if (!response || !response->framebuffers || !response->framebuffer_count ||
        response->framebuffer_count > FRAMEBUFFER_COUNT_MAX) return -1;
    for (uint64_t i = 0; i < response->framebuffer_count; ++i) {
        framebuffer_surface_t candidate;
        if (!framebuffer_candidate(response->framebuffers[i], &candidate))
            continue;
        memobj_t *candidate_memobj = memobj_wrap_framebuffer(
            candidate.phys_page_base, candidate.mapping_pages);
        flags = spin_lock_irqsave(&writer_state_lock);
        surface = candidate;
        surface_memobj = candidate_memobj;
        surface_ready = 1;
        spin_unlock_irqrestore(&writer_state_lock, flags);
        return 0;
    }
    return -1;
}

const framebuffer_surface_t *framebuffer_get_surface(void) {
    return surface_ready ? &surface : 0;
}

int framebuffer_get_physical_range(uint64_t *base_out,
                                   uint64_t *byte_size_out) {
    if (!surface_ready || !base_out || !byte_size_out || !surface.byte_size ||
        surface.phys_base > UINT64_MAX - surface.byte_size)
        return -1;
    *base_out = surface.phys_base;
    *byte_size_out = surface.byte_size;
    return 0;
}

struct memobj *framebuffer_get_memobj(void) {
    return surface_ready ? surface_memobj : 0;
}

static uint32_t pack_channel(uint8_t value, uint8_t size, uint8_t shift) {
    uint32_t maximum = (1U << size) - 1U;
    uint32_t scaled = ((uint32_t)value * maximum + 127U) / 255U;
    return scaled << shift;
}

int framebuffer_put_pixel(uint64_t x, uint64_t y, uint8_t red, uint8_t green,
                          uint8_t blue) {
    if (!surface_ready || x >= surface.width || y >= surface.height) return -1;
    if (framebuffer_writer_enter() != 0) return -1;
    uint32_t pixel = pack_channel(red, surface.red_size, surface.red_shift) |
                     pack_channel(green, surface.green_size,
                                  surface.green_shift) |
                     pack_channel(blue, surface.blue_size, surface.blue_shift);
    surface.pixels[y * surface.pitch_pixels + x] = pixel;
    framebuffer_writer_leave();
    return 0;
}

int framebuffer_fill_rect(uint64_t x, uint64_t y, uint64_t width,
                          uint64_t height, uint8_t red, uint8_t green,
                          uint8_t blue) {
    if (!surface_ready || x > surface.width || y > surface.height) return -1;
    if (!width || !height || x == surface.width || y == surface.height) return 0;
    if (width > surface.width - x) width = surface.width - x;
    if (height > surface.height - y) height = surface.height - y;
    if (framebuffer_writer_enter() != 0) return -1;
    uint32_t pixel = pack_channel(red, surface.red_size, surface.red_shift) |
                     pack_channel(green, surface.green_size,
                                  surface.green_shift) |
                     pack_channel(blue, surface.blue_size, surface.blue_shift);
    for (uint64_t row = y; row < y + height; ++row) {
        volatile uint32_t *line = surface.pixels + row * surface.pitch_pixels + x;
        for (uint64_t column = 0; column < width; ++column)
            line[column] = pixel;
    }
    framebuffer_writer_leave();
    return 0;
}

int framebuffer_present_row(uint64_t y, const uint32_t *pixels,
                            uint64_t width) {
    if (framebuffer_writer_enter() != 0) return -1;
    int result = framebuffer_present_row_held(y, pixels, width);
    framebuffer_writer_leave();
    return result;
}

int framebuffer_present_row_held(uint64_t y, const uint32_t *pixels,
                                 uint64_t width) {
    return framebuffer_present_span_held(0, y, pixels, width);
}

int framebuffer_present_span_held(uint64_t x, uint64_t y,
                                  const uint32_t *pixels, uint64_t width) {
    if (!surface_ready || !pixels || y >= surface.height ||
        x >= surface.width || !width || width > surface.width - x)
        return -1;
    volatile uint32_t *destination =
        surface.pixels + y * surface.pitch_pixels + x;
    for (uint64_t i = 0; i < width; ++i) destination[i] = pixels[i];
    return 0;
}

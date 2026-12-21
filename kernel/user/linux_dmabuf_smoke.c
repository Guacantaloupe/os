#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include "linux-dmabuf-v1-client-header.h"
#include "xdg-shell-client-header.h"
#include "linux_dmabuf_server.h"

/* Runs against the compositor's real socket in the framebuffer demo. */
typedef struct {
    struct wl_compositor *compositor;
    struct xdg_wm_base *shell;
    struct zwp_linux_dmabuf_v1 *dmabuf;
    uint32_t version;
    int formats, configured, released;
} smoke_state_t;

static void format(void *data, struct zwp_linux_dmabuf_v1 *obj, uint32_t fmt) {
    (void)obj;
    if (fmt == 0x34325258U) ((smoke_state_t *)data)->formats++;
}
static void modifier(void *data, struct zwp_linux_dmabuf_v1 *obj, uint32_t fmt,
                     uint32_t hi, uint32_t lo) {
    (void)data; (void)obj; (void)fmt; (void)hi; (void)lo;
}
static const struct zwp_linux_dmabuf_v1_listener dmabuf_listener = {
    .format = format, .modifier = modifier,
};

typedef struct {
    int table, main, target, formats, done, tranche;
    dev_t expected_device;
} feedback_state_t;
static void feedback_table(void *data, struct zwp_linux_dmabuf_feedback_v1 *obj,
                           int32_t fd, uint32_t size) {
    (void)obj;
    feedback_state_t *s = data;
    if (size == 64) {
        const uint32_t *table = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (table != MAP_FAILED) {
            const uint32_t expected[] = {
                OS_DRM_FORMAT_XRGB8888, OS_DRM_FORMAT_ARGB8888,
                OS_DRM_FORMAT_XBGR8888, OS_DRM_FORMAT_ABGR8888,
            };
            s->table = 1;
            for (unsigned i = 0; i < 4; ++i)
                if (table[i * 4] != expected[i] || table[i * 4 + 1] ||
                    table[i * 4 + 2] || table[i * 4 + 3])
                    s->table = 0;
            munmap((void *)table, size);
        }
    }
    close(fd);
}
static int feedback_device_valid(const struct wl_array *device, dev_t expected) {
    dev_t identity = 0;
    if (device->size != sizeof(identity)) return 0;
    memcpy(&identity, device->data, sizeof(identity));
    return expected && identity == expected;
}
static void feedback_main(void *data, struct zwp_linux_dmabuf_feedback_v1 *obj,
                          struct wl_array *device) {
    (void)obj;
    feedback_state_t *s = data;
    s->main = feedback_device_valid(device, s->expected_device);
}
static void feedback_target(void *data, struct zwp_linux_dmabuf_feedback_v1 *obj,
                            struct wl_array *device) {
    (void)obj;
    feedback_state_t *s = data;
    s->target = feedback_device_valid(device, s->expected_device);
}
static void feedback_formats(void *data, struct zwp_linux_dmabuf_feedback_v1 *obj,
                             struct wl_array *indices) {
    (void)obj;
    const uint16_t *values = indices->data;
    ((feedback_state_t *)data)->formats = indices->size == 8 &&
        values[0] == 0 && values[1] == 1 && values[2] == 2 && values[3] == 3;
}
static void feedback_flags(void *data, struct zwp_linux_dmabuf_feedback_v1 *obj,
                           uint32_t flags) { (void)data; (void)obj; (void)flags; }
static void feedback_tranche(void *data, struct zwp_linux_dmabuf_feedback_v1 *obj) {
    (void)obj; ((feedback_state_t *)data)->tranche = 1;
}
static void feedback_done(void *data, struct zwp_linux_dmabuf_feedback_v1 *obj) {
    (void)obj; ((feedback_state_t *)data)->done = 1;
}
static const struct zwp_linux_dmabuf_feedback_v1_listener feedback_listener = {
    .done = feedback_done, .format_table = feedback_table,
    .main_device = feedback_main, .tranche_done = feedback_tranche,
    .tranche_target_device = feedback_target, .tranche_formats = feedback_formats,
    .tranche_flags = feedback_flags,
};
static void global(void *data, struct wl_registry *registry, uint32_t name,
                   const char *interface, uint32_t version) {
    smoke_state_t *s = data;
    if (!strcmp(interface, "wl_compositor"))
        s->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 1);
    else if (!strcmp(interface, "xdg_wm_base"))
        s->shell = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
    else if (!strcmp(interface, "zwp_linux_dmabuf_v1")) {
        s->version = version < 4 ? version : 4;
        s->dmabuf = wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface,
                                     s->version);
        zwp_linux_dmabuf_v1_add_listener(s->dmabuf, &dmabuf_listener, s);
    }
}
static void removed(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data; (void)registry; (void)name;
}
static const struct wl_registry_listener registry_listener = {global, removed};
static void ping(void *data, struct xdg_wm_base *shell, uint32_t serial) {
    (void)data; xdg_wm_base_pong(shell, serial);
}
static const struct xdg_wm_base_listener shell_listener = {ping};
static void configure(void *data, struct xdg_surface *surface, uint32_t serial) {
    xdg_surface_ack_configure(surface, serial);
    ((smoke_state_t *)data)->configured = 1;
}
static const struct xdg_surface_listener surface_listener = {configure};
static void top_configure(void *data, struct xdg_toplevel *top, int32_t w,
                          int32_t h, struct wl_array *states) {
    (void)data; (void)top; (void)w; (void)h; (void)states;
}
static void top_close(void *data, struct xdg_toplevel *top) { (void)data; (void)top; }
static const struct xdg_toplevel_listener top_listener = {
    .configure = top_configure, .close = top_close,
};
static void released(void *data, struct wl_buffer *buffer) {
    (void)buffer; ((smoke_state_t *)data)->released = 1;
}
static const struct wl_buffer_listener buffer_listener = {released};

typedef struct {
    struct wl_buffer *buffer;
    int failed;
} async_import_t;

static void async_created(void *data, struct zwp_linux_buffer_params_v1 *params,
                          struct wl_buffer *buffer) {
    (void)params;
    ((async_import_t *)data)->buffer = buffer;
}

static void async_failed(void *data, struct zwp_linux_buffer_params_v1 *params) {
    (void)params;
    ((async_import_t *)data)->failed = 1;
}

static const struct zwp_linux_buffer_params_v1_listener async_listener = {
    .created = async_created, .failed = async_failed,
};

/* Exercise a padded 4K buffer through import, snapshot and presentation. */
static int smoke_4k(struct wl_display *display, smoke_state_t *state,
                    struct wl_surface *surface, int device,
                    const volatile uint64_t *checksum,
                    const volatile int *presented) {
    enum { width = 3840, height = 2160, stride = width * 4 + 64, offset = 4 };
    const size_t length = ((size_t)offset + (size_t)stride * height + 4095U) &
                          ~(size_t)4095U;
    int source = -1, exported = -1, result = -1;
    void *mapping = MAP_FAILED;
    struct zwp_linux_buffer_params_v1 *params = NULL;
    struct wl_buffer *buffer = NULL;
    source = memfd_create("wayland-dmabuf-4k", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (source < 0 || posix_fallocate(source, 0, (off_t)length) ||
        fcntl(source, F_ADD_SEALS, F_SEAL_SHRINK)) goto done;
    struct { uint32_t memfd, flags; uint64_t offset, size; } create = {
        (uint32_t)source, 1, 0, length,
    };
    exported = ioctl(device, 0x40187542UL, &create);
    if (exported < 0) goto done;
    mapping = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, exported, 0);
    if (mapping == MAP_FAILED) goto done;
    uint64_t sync = 2U;
    if (ioctl(exported, 0x40086200UL, &sync) != 0) goto done;
    uint8_t *pixels = (uint8_t *)mapping + offset;
    *(uint32_t *)pixels = 0xff112233U;
    *(uint32_t *)(pixels + (height - 1U) * stride + (width - 1U) * 4U) = 0xffaabbccU;
    sync = 6U;
    if (ioctl(exported, 0x40086200UL, &sync) != 0) goto done;
    params = zwp_linux_dmabuf_v1_create_params(state->dmabuf);
    zwp_linux_buffer_params_v1_add(params, exported, 0, offset, stride, 0, 0);
    buffer = zwp_linux_buffer_params_v1_create_immed(
        params, width, height, OS_DRM_FORMAT_XRGB8888, 0);
    wl_buffer_add_listener(buffer, &buffer_listener, state);
    state->released = 0;
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, width, height);
    wl_surface_commit(surface);
    uint64_t expected = 1469598103934665603ULL;
    for (uint32_t i = 0; i < (uint32_t)width * height; ++i) {
        uint32_t pixel = i == 0 ? 0xff112233U :
            i == (uint32_t)width * height - 1U ? 0xffaabbccU : 0U;
        expected = (expected ^ pixel) * 1099511628211ULL;
    }
    if (wl_display_roundtrip(display) >= 0 && state->released && checksum &&
        *checksum == expected && presented && *presented) {
        printf("Wayland linux-dmabuf 4K import and presentation: PASS\n");
        result = 0;
    }
done:
    if (buffer) wl_buffer_destroy(buffer);
    if (params) zwp_linux_buffer_params_v1_destroy(params);
    if (mapping != MAP_FAILED) munmap(mapping, length);
    if (exported >= 0) close(exported);
    if (source >= 0) close(source);
    return result;
}

int os_linux_dmabuf_smoke(const char *socket_path, const volatile uint64_t *checksum,
                          const volatile int *presented) {
    smoke_state_t s = {0};
    struct wl_display *display = wl_display_connect(socket_path);
    struct wl_registry *registry = NULL;
    struct wl_surface *surface = NULL;
    struct xdg_surface *xdg = NULL;
    struct xdg_toplevel *top = NULL;
    struct zwp_linux_buffer_params_v1 *params = NULL;
    struct zwp_linux_dmabuf_feedback_v1 *default_feedback = NULL, *surface_feedback = NULL;
    feedback_state_t feedback[2] = {{0}, {0}};
    struct wl_buffer *buffer = NULL;
    struct wl_buffer *discarded = NULL;
    async_import_t async = {0};
    int device = -1, source = -1, exported = -1, result = -1;
    struct stat device_stat;
    uint32_t *pixels = MAP_FAILED;
    if (!display) goto done;
    device = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
    if (device < 0 || fstat(device, &device_stat) != 0 ||
        !S_ISCHR(device_stat.st_mode) || !device_stat.st_rdev) goto done;
    dev_t expected_device = device_stat.st_rdev;
    const char *drm_nodes[] = {"/dev/dri/renderD128", "/dev/dri/card0"};
    for (unsigned i = 0; i < sizeof(drm_nodes) / sizeof(drm_nodes[0]); ++i) {
        struct stat st;
        if (stat(drm_nodes[i], &st) == 0 && S_ISCHR(st.st_mode) &&
            ((st.st_rdev >> 8) & 0xfffU) == 226) {
            expected_device = st.st_rdev;
            break;
        }
    }
    feedback[0].expected_device = feedback[1].expected_device = expected_device;
    registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, &s);
    if (wl_display_roundtrip(display) < 0 || !s.compositor || !s.shell || !s.dmabuf ||
        s.version < 4)
        goto done;
    xdg_wm_base_add_listener(s.shell, &shell_listener, &s);
    if (wl_display_roundtrip(display) < 0 || (s.version < 4 && !s.formats)) goto done;
    surface = wl_compositor_create_surface(s.compositor);
    if (s.version >= 4) {
        default_feedback = zwp_linux_dmabuf_v1_get_default_feedback(s.dmabuf);
        surface_feedback = zwp_linux_dmabuf_v1_get_surface_feedback(s.dmabuf, surface);
        zwp_linux_dmabuf_feedback_v1_add_listener(default_feedback, &feedback_listener, &feedback[0]);
        zwp_linux_dmabuf_feedback_v1_add_listener(surface_feedback, &feedback_listener, &feedback[1]);
        if (wl_display_roundtrip(display) < 0) goto done;
        for (unsigned i = 0; i < 2; ++i)
            if (!feedback[i].table || !feedback[i].main || !feedback[i].target ||
                !feedback[i].formats || !feedback[i].tranche || !feedback[i].done) goto done;
    }
    xdg = xdg_wm_base_get_xdg_surface(s.shell, surface);
    xdg_surface_add_listener(xdg, &surface_listener, &s);
    top = xdg_surface_get_toplevel(xdg);
    xdg_toplevel_add_listener(top, &top_listener, &s);
    wl_surface_commit(surface);
    if (wl_display_roundtrip(display) < 0 || !s.configured) goto done;
    source = memfd_create("wayland-dmabuf-smoke", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (device < 0 || source < 0 || posix_fallocate(source, 0, 8192) ||
        fcntl(source, F_ADD_SEALS, F_SEAL_SHRINK)) goto done;
    struct { uint32_t memfd, flags; uint64_t offset, size; } create = {
        (uint32_t)source, 1, 4096, 4096,
    };
    exported = ioctl(device, 0x40187542UL, &create);
    if (exported < 0) goto done;
    pixels = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, exported, 0);
    if (pixels == MAP_FAILED) goto done;
    uint64_t sync = 2U; /* DMA_BUF_SYNC_START | WRITE */
    if (ioctl(exported, 0x40086200UL, &sync) != 0) goto done;
    for (unsigned i = 0; i < 256; ++i) pixels[i] = 0xff123456U;
    sync = 6U; /* DMA_BUF_SYNC_END | WRITE */
    if (ioctl(exported, 0x40086200UL, &sync) != 0) goto done;
    params = zwp_linux_dmabuf_v1_create_params(s.dmabuf);
    zwp_linux_buffer_params_v1_add(params, exported, 0, 0, 64, 0, 0);
    buffer = zwp_linux_buffer_params_v1_create_immed(
        params, 16, 16, OS_DRM_FORMAT_XRGB8888, 0);
    wl_buffer_add_listener(buffer, &buffer_listener, &s);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, 16, 16);
    wl_surface_commit(surface);
    uint64_t expected = 1469598103934665603ULL;
    for (unsigned i = 0; i < 256; ++i)
        expected = (expected ^ 0xff123456U) * 1099511628211ULL;
    if (wl_display_roundtrip(display) < 0 || !s.released || !checksum ||
        *checksum != expected || !presented || !*presented)
        goto done;
    wl_buffer_destroy(buffer);
    buffer = NULL;
    zwp_linux_buffer_params_v1_destroy(params);
    params = NULL;
    s.released = 0;
    sync = 2U;
    if (ioctl(exported, 0x40086200UL, &sync) != 0) goto done;
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x)
            pixels[y * 16 + x] = 0xff563412U + (y << 8);
    sync = 6U;
    if (ioctl(exported, 0x40086200UL, &sync) != 0) goto done;

    /* A destroyed pending buffer must not leave a dangling server reference. */
    params = zwp_linux_dmabuf_v1_create_params(s.dmabuf);
    zwp_linux_buffer_params_v1_add(params, exported, 0, 0, 64, 0, 0);
    discarded = zwp_linux_buffer_params_v1_create_immed(
        params, 16, 16, OS_DRM_FORMAT_XRGB8888, 0);
    wl_surface_attach(surface, discarded, 0, 0);
    wl_buffer_destroy(discarded);
    discarded = NULL;
    zwp_linux_buffer_params_v1_destroy(params);
    params = NULL;
    wl_surface_commit(surface);
    if (wl_display_roundtrip(display) < 0) goto done;

    /* Replacing a pending buffer must detach its destruction listener. */
    params = zwp_linux_dmabuf_v1_create_params(s.dmabuf);
    zwp_linux_buffer_params_v1_add(params, exported, 0, 0, 64, 0, 0);
    discarded = zwp_linux_buffer_params_v1_create_immed(
        params, 16, 16, OS_DRM_FORMAT_XRGB8888, 0);
    wl_surface_attach(surface, discarded, 0, 0);
    zwp_linux_buffer_params_v1_destroy(params);
    params = NULL;
    params = zwp_linux_dmabuf_v1_create_params(s.dmabuf);
    zwp_linux_buffer_params_v1_add(params, exported, 0, 0, 64, 0, 0);
    buffer = zwp_linux_buffer_params_v1_create_immed(params, 16, 16,
        OS_DRM_FORMAT_ABGR8888, ZWP_LINUX_BUFFER_PARAMS_V1_FLAGS_Y_INVERT);
    wl_buffer_add_listener(buffer, &buffer_listener, &s);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_buffer_destroy(discarded);
    discarded = NULL;
    wl_surface_damage(surface, 0, 0, 16, 16);
    wl_surface_commit(surface);
    expected = 1469598103934665603ULL;
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x)
            expected = (expected ^ (0xff123456U + ((15U - y) << 8))) *
                1099511628211ULL;
    if (wl_display_roundtrip(display) < 0 || !s.released ||
        *checksum != expected || !*presented) goto done;

    zwp_linux_buffer_params_v1_destroy(params);
    params = zwp_linux_dmabuf_v1_create_params(s.dmabuf);
    zwp_linux_buffer_params_v1_add_listener(params, &async_listener, &async);
    zwp_linux_buffer_params_v1_add(params, exported, 0, 0, 64, 0, 0);
    zwp_linux_buffer_params_v1_create(params, 16, 16, OS_DRM_FORMAT_XRGB8888, 0);
    if (wl_display_roundtrip(display) < 0 || !async.buffer || async.failed) goto done;
    wl_buffer_destroy(async.buffer);
    async.buffer = NULL;
    zwp_linux_buffer_params_v1_destroy(params);
    params = zwp_linux_dmabuf_v1_create_params(s.dmabuf);
    zwp_linux_buffer_params_v1_add_listener(params, &async_listener, &async);
    /* A regular memfd cannot be imported as a DMA-BUF. The asynchronous
     * request must fail without disconnecting the client. */
    zwp_linux_buffer_params_v1_add(params, source, 0, 0, 64, 0, 0);
    zwp_linux_buffer_params_v1_create(params, 16, 16, OS_DRM_FORMAT_XRGB8888, 0);
    if (wl_display_roundtrip(display) >= 0 && async.failed && !async.buffer &&
        smoke_4k(display, &s, surface, device, checksum, presented) == 0)
        result = 0;
done:
    if (async.buffer) wl_buffer_destroy(async.buffer);
    if (discarded) wl_buffer_destroy(discarded);
    if (buffer) wl_buffer_destroy(buffer);
    if (params) zwp_linux_buffer_params_v1_destroy(params);
    if (surface_feedback) zwp_linux_dmabuf_feedback_v1_destroy(surface_feedback);
    if (default_feedback) zwp_linux_dmabuf_feedback_v1_destroy(default_feedback);
    if (top) xdg_toplevel_destroy(top);
    if (xdg) xdg_surface_destroy(xdg);
    if (surface) wl_surface_destroy(surface);
    if (s.dmabuf) zwp_linux_dmabuf_v1_destroy(s.dmabuf);
    if (s.shell) xdg_wm_base_destroy(s.shell);
    if (s.compositor) wl_compositor_destroy(s.compositor);
    if (registry) wl_registry_destroy(registry);
    if (display) wl_display_disconnect(display);
    if (pixels != MAP_FAILED) munmap(pixels, 4096);
    if (exported >= 0) close(exported);
    if (source >= 0) close(source);
    if (device >= 0) close(device);
    printf("Wayland linux-dmabuf import smoke: %s\n", result ? "FAIL" : "PASS");
    return result;
}

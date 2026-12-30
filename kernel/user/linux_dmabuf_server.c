#define _GNU_SOURCE
#include "linux_dmabuf_server.h"
#include "linux_dmabuf_sync.h"
#include "wayland_buffer_limits.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include "linux-dmabuf-v1-server-header.h"

#define OS_DMABUF_MAX_BYTES (256ULL * 1024 * 1024)

/* The feedback table and the legacy format events use the same ordering. */
static const uint32_t dmabuf_formats[] = {
    OS_DRM_FORMAT_XRGB8888, OS_DRM_FORMAT_ARGB8888,
    OS_DRM_FORMAT_XBGR8888, OS_DRM_FORMAT_ABGR8888,
};
typedef struct {
    uint32_t format, padding;
    uint64_t modifier;
} dmabuf_format_entry_t;
#define DMABUF_FORMAT_COUNT (sizeof(dmabuf_formats) / sizeof(dmabuf_formats[0]))
_Static_assert(sizeof(dmabuf_format_entry_t) == 16, "DMA-BUF format table entry");

static int format_supported(uint32_t format) {
    for (unsigned i = 0; i < DMABUF_FORMAT_COUNT; ++i)
        if (dmabuf_formats[i] == format) return 1;
    return 0;
}

typedef struct {
    int fd;
    uint32_t offset, stride;
    uint64_t modifier;
} dmabuf_plane_t;

typedef struct {
    dmabuf_plane_t planes[4];
    unsigned mask;
    int used;
} dmabuf_params_t;

typedef struct {
    int fd;
    int access_active, access_failed;
    void *mapping;
    size_t length;
    os_linux_dmabuf_view_t view;
} dmabuf_buffer_t;

static void resource_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

static void params_free(struct wl_resource *resource) {
    dmabuf_params_t *params = wl_resource_get_user_data(resource);
    if (!params) return;
    for (unsigned i = 0; i < 4; ++i)
        if (params->mask & (1U << i)) close(params->planes[i].fd);
    free(params);
}

static void buffer_free(struct wl_resource *resource) {
    dmabuf_buffer_t *buffer = wl_resource_get_user_data(resource);
    if (!buffer) return;
    if (buffer->access_active)
        (void)os_dmabuf_sync(buffer->fd, OS_DMA_SYNC_READ | OS_DMA_SYNC_END);
    munmap(buffer->mapping, buffer->length);
    close(buffer->fd);
    free(buffer);
}

static const struct wl_buffer_interface buffer_impl = {
    .destroy = resource_destroy,
};

static void params_add(struct wl_client *client, struct wl_resource *resource,
                       int32_t fd, uint32_t index, uint32_t offset,
                       uint32_t stride, uint32_t hi, uint32_t lo) {
    (void)client;
    dmabuf_params_t *params = wl_resource_get_user_data(resource);
    if (params->used || index >= 4 || (params->mask & (1U << index))) {
        close(fd);
        wl_resource_post_error(resource, params->used
            ? ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED
            : index >= 4 ? ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_IDX
                         : ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_SET,
            "invalid or duplicate dma-buf plane");
        return;
    }
    params->planes[index] = (dmabuf_plane_t){fd, offset, stride,
                                           ((uint64_t)hi << 32) | lo};
    params->mask |= 1U << index;
}

static struct wl_resource *import_buffer(struct wl_client *client,
        struct wl_resource *resource, uint32_t id, int32_t width,
        int32_t height, uint32_t format, uint32_t flags) {
    dmabuf_params_t *params = wl_resource_get_user_data(resource);
    if (params->used) {
        wl_resource_post_error(resource, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED,
                               "dma-buf parameters already used");
        return NULL;
    }
    params->used = 1;
    if (!(params->mask & 1U)) {
        wl_resource_post_error(resource, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INCOMPLETE,
                               "missing plane zero");
        return NULL;
    }
    if (params->mask != 1U || !format_supported(format)) {
        wl_resource_post_error(resource, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_FORMAT,
                               "unsupported dma-buf format or planes");
        return NULL;
    }
    if (width <= 0 || height <= 0 ||
        (uint32_t)width > OS_WAYLAND_MAX_BUFFER_EDGE ||
        (uint32_t)height > OS_WAYLAND_MAX_BUFFER_EDGE) {
        wl_resource_post_error(resource, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_DIMENSIONS,
                               "invalid dma-buf dimensions");
        return NULL;
    }
    dmabuf_plane_t *plane = &params->planes[0];
#if defined(WAYLAND_SURFACE_DIAG)
    unsigned int plane_count = 0;
    for (unsigned int plane_index = 0; plane_index < 4; ++plane_index)
        if (params->mask & (1U << plane_index)) ++plane_count;
    printf("Wayland dmabuf params raw_format=0x%08x raw_modifier=0x%016llx "
           "width=%d height=%d stride=%u offset=%u plane_count=%u "
           "plane_mask=0x%x flags=0x%x\n",
           format, (unsigned long long)plane->modifier, width, height,
           plane->stride, plane->offset, plane_count, params->mask, flags);
    fflush(stdout);
#endif
    if (flags & ~ZWP_LINUX_BUFFER_PARAMS_V1_FLAGS_Y_INVERT || plane->modifier != 0) {
        if (!id) zwp_linux_buffer_params_v1_send_failed(resource);
        else wl_resource_post_error(resource,
            ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER,
            "unsupported dma-buf layout");
        return NULL;
    }
    uint64_t row = (uint64_t)(uint32_t)width * 4;
    uint64_t end = (uint64_t)plane->offset +
                   (uint64_t)(height - 1) * plane->stride + row;
    if (plane->stride < row || plane->stride > INT_MAX ||
        (plane->stride & 3U) || (plane->offset & 3U) || end > OS_DMABUF_MAX_BYTES) {
        wl_resource_post_error(resource, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_OUT_OF_BOUNDS,
                               "invalid dma-buf stride or offset");
        return NULL;
    }
    struct stat st;
    if (fstat(plane->fd, &st) != 0 || st.st_size < 0 ||
        ((uint64_t)st.st_size && end > (uint64_t)st.st_size) ||
        os_dmabuf_sync(plane->fd, OS_DMA_SYNC_READ) != 0) {
        if (!id) zwp_linux_buffer_params_v1_send_failed(resource);
        else wl_resource_post_error(resource,
            ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER, "not a usable dma-buf");
        return NULL;
    }
    if (os_dmabuf_sync(plane->fd, OS_DMA_SYNC_READ | OS_DMA_SYNC_END) != 0) {
        if (!id) zwp_linux_buffer_params_v1_send_failed(resource);
        else wl_resource_post_error(resource,
            ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER, "dma-buf synchronization failed");
        return NULL;
    }
    void *mapping = mmap(NULL, (size_t)end, PROT_READ, MAP_SHARED, plane->fd, 0);
    if (mapping == MAP_FAILED) {
        if (!id) zwp_linux_buffer_params_v1_send_failed(resource);
        else wl_resource_post_error(resource,
            ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER, "dma-buf mapping failed");
        return NULL;
    }
    dmabuf_buffer_t *buffer = calloc(1, sizeof(*buffer));
    struct wl_resource *wl_buffer = buffer
        ? wl_resource_create(client, &wl_buffer_interface, 1, id) : NULL;
    if (!wl_buffer) {
        free(buffer);
        munmap(mapping, (size_t)end);
        wl_client_post_no_memory(client);
        return NULL;
    }
    buffer->fd = plane->fd;
    buffer->mapping = mapping;
    buffer->length = (size_t)end;
    buffer->view = (os_linux_dmabuf_view_t){
        .pixels = (const uint8_t *)mapping + plane->offset,
        .width = width, .height = height, .stride = (int32_t)plane->stride,
        .format = (format == OS_DRM_FORMAT_XRGB8888 ||
                   format == OS_DRM_FORMAT_XBGR8888)
                    ? WL_SHM_FORMAT_XRGB8888 : WL_SHM_FORMAT_ARGB8888,
        .inverted = !!(flags & ZWP_LINUX_BUFFER_PARAMS_V1_FLAGS_Y_INVERT),
        .swap_red_blue = format == OS_DRM_FORMAT_XBGR8888 ||
                         format == OS_DRM_FORMAT_ABGR8888,
        .raw_format = format,
        .raw_modifier = plane->modifier,
        .raw_planes = 1,
        .raw_offset = plane->offset,
        .raw_flags = flags,
    };
#if defined(WAYLAND_SURFACE_DIAG)
    printf("Wayland dmabuf import accepted raw_format=0x%08x raw_modifier=0x%016llx "
           "width=%d height=%d stride=%u offset=%u planes=1 flags=0x%x "
           "plane_mask=0x%x normalized=0x%08x swap_rb=%d inverted=%d "
           "sync=DMA_BUF_IOCTL_SYNC_READ+END map=mmap egl_image=no\n",
           format, (unsigned long long)plane->modifier, width, height,
           plane->stride, plane->offset, flags, params->mask,
           buffer->view.format, buffer->view.swap_red_blue,
           buffer->view.inverted);
    fflush(stdout);
#endif
    params->mask &= ~1U;
    wl_resource_set_implementation(wl_buffer, &buffer_impl, buffer, buffer_free);
    return wl_buffer;
}

static void params_create(struct wl_client *client, struct wl_resource *resource,
                          int32_t width, int32_t height, uint32_t format,
                          uint32_t flags) {
    struct wl_resource *buffer = import_buffer(client, resource, 0, width, height,
                                               format, flags);
    if (buffer) zwp_linux_buffer_params_v1_send_created(resource, buffer);
}

static void params_create_immed(struct wl_client *client, struct wl_resource *resource,
        uint32_t id, int32_t width, int32_t height, uint32_t format, uint32_t flags) {
    (void)import_buffer(client, resource, id, width, height, format, flags);
}

static const struct zwp_linux_buffer_params_v1_interface params_impl = {
    .destroy = resource_destroy, .add = params_add,
    .create = params_create, .create_immed = params_create_immed,
};

static void create_params(struct wl_client *client, struct wl_resource *resource,
                          uint32_t id) {
    dmabuf_params_t *params = calloc(1, sizeof(*params));
    struct wl_resource *object = params ? wl_resource_create(client,
        &zwp_linux_buffer_params_v1_interface, wl_resource_get_version(resource), id) : NULL;
    if (!object) { free(params); wl_client_post_no_memory(client); return; }
    wl_resource_set_implementation(object, &params_impl, params, params_free);
}

static const struct zwp_linux_dmabuf_feedback_v1_interface feedback_impl = {
    .destroy = resource_destroy,
};

static void send_feedback(struct wl_client *client, struct wl_resource *resource,
                          uint32_t id) {
    os_linux_dmabuf_server_t *server = wl_resource_get_user_data(resource);
    struct wl_resource *feedback = wl_resource_create(client,
        &zwp_linux_dmabuf_feedback_v1_interface, 4, id);
    if (!feedback) { wl_client_post_no_memory(client); return; }
    wl_resource_set_implementation(feedback, &feedback_impl, NULL, NULL);
    struct wl_array device = {sizeof(server->device), sizeof(server->device),
                              &server->device};
    uint16_t indices[] = {0, 1, 2, 3};
    struct wl_array formats = {sizeof(indices), sizeof(indices), indices};
    zwp_linux_dmabuf_feedback_v1_send_format_table(
        feedback, server->table_fd, DMABUF_FORMAT_COUNT * sizeof(dmabuf_format_entry_t));
    zwp_linux_dmabuf_feedback_v1_send_main_device(feedback, &device);
    zwp_linux_dmabuf_feedback_v1_send_tranche_target_device(feedback, &device);
    zwp_linux_dmabuf_feedback_v1_send_tranche_flags(feedback, 0);
    zwp_linux_dmabuf_feedback_v1_send_tranche_formats(feedback, &formats);
    zwp_linux_dmabuf_feedback_v1_send_tranche_done(feedback);
    zwp_linux_dmabuf_feedback_v1_send_done(feedback);
}

static void surface_feedback(struct wl_client *client, struct wl_resource *resource,
                             uint32_t id, struct wl_resource *surface) {
    (void)surface;
    send_feedback(client, resource, id);
}

static const struct zwp_linux_dmabuf_v1_interface dmabuf_impl = {
    .destroy = resource_destroy, .create_params = create_params,
    .get_default_feedback = send_feedback, .get_surface_feedback = surface_feedback,
};

static void bind_dmabuf(struct wl_client *client, void *data, uint32_t version,
                        uint32_t id) {
    struct wl_resource *resource = wl_resource_create(client,
        &zwp_linux_dmabuf_v1_interface, version, id);
    if (!resource) { wl_client_post_no_memory(client); return; }
    wl_resource_set_implementation(resource, &dmabuf_impl, data, NULL);
    if (version < 4) {
        for (unsigned i = 0; i < DMABUF_FORMAT_COUNT; ++i) {
            zwp_linux_dmabuf_v1_send_format(resource, dmabuf_formats[i]);
            if (version >= 3)
                zwp_linux_dmabuf_v1_send_modifier(resource, dmabuf_formats[i], 0, 0);
        }
    }
}

int os_linux_dmabuf_init(os_linux_dmabuf_server_t *server, struct wl_display *display) {
    if (!server || !display) return -1;
    *server = (os_linux_dmabuf_server_t){.table_fd = -1};
    const char *nodes[] = {"/dev/dri/renderD128", "/dev/dri/card0"};
    int version = 3;
    for (unsigned i = 0; i < sizeof(nodes) / sizeof(nodes[0]); ++i) {
        struct stat st;
        if (stat(nodes[i], &st) == 0 && S_ISCHR(st.st_mode) &&
            ((st.st_rdev >> 8) & 0xfffU) == 226) {
            server->device = st.st_rdev;
            version = 4;
            break;
        }
    }
    if (version < 4) {
        /* The OS can export CPU-coherent linear buffers through udmabuf.
         * compositor software render device identifies itself with this node's
         * st_rdev and imports buffers through its udmabuf allocator. */
        struct stat st;
        if (stat("/dev/udmabuf", &st) == 0 && S_ISCHR(st.st_mode) && st.st_rdev) {
            server->device = st.st_rdev;
            version = 4;
        }
    }
    if (version == 4) {
        dmabuf_format_entry_t table[DMABUF_FORMAT_COUNT] = {0};
        for (unsigned i = 0; i < DMABUF_FORMAT_COUNT; ++i)
            table[i].format = dmabuf_formats[i];
        int fd = memfd_create("os-dmabuf-formats", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        if (fd >= 0 && write(fd, table, sizeof(table)) == sizeof(table) &&
            fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW |
                  F_SEAL_WRITE | F_SEAL_SEAL) == 0)
            server->table_fd = fd;
        else {
            if (fd >= 0) close(fd);
            version = 3;
        }
    }
    server->global = wl_global_create(display, &zwp_linux_dmabuf_v1_interface,
                                       version, server, bind_dmabuf);
    if (!server->global) {
        if (server->table_fd >= 0) close(server->table_fd);
        server->table_fd = -1;
        return -1;
    }
    printf("Wayland linux-dmabuf v%d device=%llu\n", version,
           (unsigned long long)server->device);
    fflush(stdout);
    return 0;
}

void os_linux_dmabuf_finish(os_linux_dmabuf_server_t *server) {
    if (!server) return;
    if (server->global) wl_global_destroy(server->global);
    if (server->table_fd >= 0) close(server->table_fd);
    *server = (os_linux_dmabuf_server_t){.table_fd = -1};
}

int os_linux_dmabuf_begin(struct wl_resource *resource, os_linux_dmabuf_view_t *view) {
#if defined(WAYLAND_SURFACE_DIAG)
    static int wayland_dmabuf_path_announced;
    if (!wayland_dmabuf_path_announced) {
        wayland_dmabuf_path_announced = 1;
        printf("Wayland dmabuf path: accepted buffers are single-plane, linear modifier 0; "
               "CPU mmap with DMA_BUF_IOCTL_SYNC READ/READ+END; no EGLImage\n");
        fflush(stdout);
    }
#endif
    if (!resource || !view ||
        !wl_resource_instance_of(resource, &wl_buffer_interface, &buffer_impl)) return 0;
    dmabuf_buffer_t *buffer = wl_resource_get_user_data(resource);
    if (!buffer || buffer->access_active || buffer->access_failed) return -1;
    if (os_dmabuf_sync(buffer->fd, OS_DMA_SYNC_READ) != 0) {
        buffer->access_failed = 1;
        return -1;
    }
    buffer->access_active = 1;
    *view = buffer->view;
    return 1;
}

int os_linux_dmabuf_end(struct wl_resource *resource) {
    dmabuf_buffer_t *buffer = wl_resource_get_user_data(resource);
    if (!buffer || !buffer->access_active) return -1;
    if (os_dmabuf_sync(buffer->fd, OS_DMA_SYNC_READ | OS_DMA_SYNC_END) != 0) {
        buffer->access_failed = 1;
        return -1;
    }
    buffer->access_active = 0;
    return 0;
}

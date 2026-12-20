#ifndef OS_LINUX_DMABUF_SERVER_H
#define OS_LINUX_DMABUF_SERVER_H

#include <stdint.h>
#include <sys/types.h>

struct wl_display;
struct wl_global;
struct wl_resource;

#define OS_DRM_FORMAT_XRGB8888 0x34325258U
#define OS_DRM_FORMAT_ARGB8888 0x34325241U
#define OS_DRM_FORMAT_XBGR8888 0x34324258U
#define OS_DRM_FORMAT_ABGR8888 0x34324241U

typedef struct {
    struct wl_global *global;
    dev_t device;
    int table_fd;
} os_linux_dmabuf_server_t;

typedef struct {
    const uint8_t *pixels;
    int32_t width, height, stride;
    uint32_t format;
    int inverted;
    int swap_red_blue;
} os_linux_dmabuf_view_t;

/* Version 4 is advertised only when a DRM device can be identified. */
int os_linux_dmabuf_init(os_linux_dmabuf_server_t *server,
                         struct wl_display *display);
/* Protocol smoke tests only: the supplied identity is never used for rendering. */
int os_linux_dmabuf_init_feedback_test(os_linux_dmabuf_server_t *server,
                                      struct wl_display *display, dev_t device);
void os_linux_dmabuf_finish(os_linux_dmabuf_server_t *server);
int os_linux_dmabuf_begin(struct wl_resource *buffer,
                          os_linux_dmabuf_view_t *view);
void os_linux_dmabuf_end(struct wl_resource *buffer);

#endif

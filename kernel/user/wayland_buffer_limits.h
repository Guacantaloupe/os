#ifndef OS_WAYLAND_BUFFER_LIMITS_H
#define OS_WAYLAND_BUFFER_LIMITS_H

/* Bound individual buffers and the compositor's total retained snapshots. */
#define OS_WAYLAND_MAX_BUFFER_EDGE 4096U
#define OS_WAYLAND_MAX_RETAINED_PIXELS (16U * 1024U * 1024U)

#endif

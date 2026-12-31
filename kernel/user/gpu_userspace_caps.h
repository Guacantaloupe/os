#ifndef OS_GPU_USERSPACE_CAPS_H
#define OS_GPU_USERSPACE_CAPS_H

/*
 * Declared userspace capability layer for the current OS image.
 *
 * This is a recorded-evidence declaration, not a runtime probe. It exists so
 * Settings and the compositor can merge "what the driver can do" with "what
 * the image's Mesa/Wayland/media userspace can actually do" without treating
 * the driver's 3D bit as an OpenGL/Vulkan pass. A runtime probe should replace
 * these values as each component gains a query of its own; until then the
 * reasons keep the limits visible.
 *
 * Evidence basis (see docs/targets/glibc-mesa.md, docs/graphics.md and
 * docs/evidence): Mesa virgl EGL/GL probes pass in QEMU and Blender headless /
 * Wayland GUI probes use the render node; GLES is built but has no direct
 * runtime record; Vulkan/Venus and a media decode/encode runtime are absent;
 * softpipe/software composition is the baseline and fallback. No Krita
 * hardware-GL, Windows Blender, VLC or general application acceptance is
 * implied.
 */

#include "gpu_capability_model.h"

static inline int os_gpu_userspace_caps_default(
    os_gpu_capability_layer_t *layer) {
    if (!layer) return -1;
    os_gpu_capability_layer_reset(layer);
    int failures = 0;
    failures += os_gpu_capability_layer_set(
                    layer, OS_GPU_CAP_OPENGL, OS_GPU_CAP_STATUS_EXPERIMENTAL,
                    OS_GPU_REASON_QEMU_ONLY, 0U, 0U) != 0;
    failures += os_gpu_capability_layer_set(
                    layer, OS_GPU_CAP_OPENGLES,
                    OS_GPU_CAP_STATUS_UNVERIFIED,
                    OS_GPU_REASON_NOT_VALIDATED, 0U, 0U) != 0;
    failures += os_gpu_capability_layer_set(
                    layer, OS_GPU_CAP_EGL, OS_GPU_CAP_STATUS_EXPERIMENTAL,
                    OS_GPU_REASON_QEMU_ONLY, 0U, 0U) != 0;
    failures += os_gpu_capability_layer_set(
                    layer, OS_GPU_CAP_VULKAN,
                    OS_GPU_CAP_STATUS_UNSUPPORTED,
                    OS_GPU_REASON_NOT_IMPLEMENTED, 0U, 0U) != 0;
    failures += os_gpu_capability_layer_set(
                    layer, OS_GPU_CAP_DMABUF,
                    OS_GPU_CAP_STATUS_EXPERIMENTAL,
                    OS_GPU_REASON_PARTIAL_IMPLEMENTATION, 0U, 0U) != 0;
    failures += os_gpu_capability_layer_set(
                    layer, OS_GPU_CAP_VIDEO_DECODE,
                    OS_GPU_CAP_STATUS_UNSUPPORTED,
                    OS_GPU_REASON_NOT_IMPLEMENTED, 0U, 0U) != 0;
    failures += os_gpu_capability_layer_set(
                    layer, OS_GPU_CAP_VIDEO_ENCODE,
                    OS_GPU_CAP_STATUS_UNSUPPORTED,
                    OS_GPU_REASON_NOT_IMPLEMENTED, 0U, 0U) != 0;
    failures += os_gpu_capability_layer_set(
                    layer, OS_GPU_CAP_SOFTWARE_FALLBACK,
                    OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE, 0U, 0U) !=
                0;
    return failures ? -1 : 0;
}

#endif

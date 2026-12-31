#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/user/gpu_capability_model.h"
#include "../kernel/user/gpu_userspace_caps.h"

static int check(int condition, const char *name) {
    if (!condition) {
        fprintf(stderr, "FAILED: %s\n", name);
        return 1;
    }
    return 0;
}

int main(void) {
    int failures = 0;

    os_gpu_capability_layer_t driver, userspace, platform, merged, extra;
    os_gpu_capability_layer_reset(&driver);
    os_gpu_capability_layer_reset(&userspace);
    os_gpu_capability_layer_reset(&platform);
    os_gpu_capability_layer_reset(&merged);
    os_gpu_capability_layer_reset(&extra);

    failures += check(os_gpu_capability_layer_set(
                          &driver, OS_GPU_CAP_DISPLAY,
                          OS_GPU_CAP_STATUS_SUPPORTED,
                          OS_GPU_REASON_NOT_IMPLEMENTED, 0U, 0U) != 0,
                      "SUPPORTED with a limitation reason is rejected");
    failures += check(os_gpu_capability_layer_set(
                          &driver, OS_GPU_CAP_DISPLAY,
                          OS_GPU_CAP_STATUS_UNSUPPORTED, OS_GPU_REASON_NONE,
                          0U, 0U) != 0,
                      "UNSUPPORTED without a reason is rejected");
    failures += check(os_gpu_capability_layer_set(
                          &driver, 0U, OS_GPU_CAP_STATUS_SUPPORTED,
                          OS_GPU_REASON_NONE, 0U, 0U) != 0,
                      "unknown capability id is rejected");
    failures += check(os_gpu_capability_layer_set(
                          &driver, OS_GPU_CAP_DISPLAY, 9U, OS_GPU_REASON_NONE,
                          0U, 0U) != 0,
                      "unknown capability status is rejected");

    /* A supported claim is only allowed when no limitation reason is set. */
    failures += check(os_gpu_capability_layer_set(
                          &driver, OS_GPU_CAP_DISPLAY,
                          OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE, 0U,
                          1U) == 0 &&
                          os_gpu_capability_layer_set(
                              &driver, OS_GPU_CAP_RENDER_2D_ACCEL,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 0U) == 0,
                      "driver reports its 2D display path");
    failures += check(os_gpu_capability_layer_set(
                          &driver, OS_GPU_CAP_RENDER_3D,
                          OS_GPU_CAP_STATUS_EXPERIMENTAL,
                          OS_GPU_REASON_PARTIAL_IMPLEMENTATION, 0U, 1U) == 0 &&
                          os_gpu_capability_layer_set(
                              &driver, OS_GPU_CAP_VULKAN,
                              OS_GPU_CAP_STATUS_UNSUPPORTED,
                              OS_GPU_REASON_NOT_IMPLEMENTED, 0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &driver, OS_GPU_CAP_VIDEO_DECODE,
                              OS_GPU_CAP_STATUS_UNSUPPORTED,
                              OS_GPU_REASON_NOT_IMPLEMENTED, 0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &driver, OS_GPU_CAP_PROCESS_ISOLATION,
                              OS_GPU_CAP_STATUS_EXPERIMENTAL,
                              OS_GPU_REASON_PARTIAL_IMPLEMENTATION, 0U, 0U) == 0,
                      "driver reports partial 3D and absent Vulkan/media");
    failures += check(os_gpu_capability_layer_set(
                          &driver, OS_GPU_CAP_SHARED_MEMORY,
                          OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE, 0U,
                          0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &driver, OS_GPU_CAP_EDID,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 256U) == 0,
                      "driver reports shared memory and EDID support");

    failures += check(os_gpu_capability_layer_set(
                          &userspace, OS_GPU_CAP_OPENGL,
                          OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE, 0U,
                          0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &userspace, OS_GPU_CAP_OPENGLES,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &userspace, OS_GPU_CAP_EGL,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &userspace, OS_GPU_CAP_VULKAN,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 0U) == 0,
                      "userspace claims GL/GLES/EGL/Vulkan");
    failures += check(os_gpu_capability_layer_set(
                          &userspace, OS_GPU_CAP_VIDEO_DECODE,
                          OS_GPU_CAP_STATUS_EXPERIMENTAL,
                          OS_GPU_REASON_PARTIAL_IMPLEMENTATION, 0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &userspace, OS_GPU_CAP_SOFTWARE_FALLBACK,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &userspace, OS_GPU_CAP_RENDER_3D,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 0U) == 0,
                      "userspace claims media, software fallback and 3D");

    failures += check(os_gpu_capability_layer_set(
                          &platform, OS_GPU_CAP_DISPLAY,
                          OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE, 0U,
                          0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &platform, OS_GPU_CAP_SOFTWARE_FALLBACK,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 0U) == 0,
                      "platform claims a display path and software fallback");

    const os_gpu_capability_layer_t *const layers[] = {
        &driver, &userspace, &platform,
    };
    failures += check(os_gpu_capability_merge(layers, 3U, &merged) == 0,
                      "three layers merge");
    failures += check(merged.count ==
                          (uint32_t)(OS_GPU_CAP_LAST - OS_GPU_CAP_DISPLAY + 1),
                      "merged layer covers every known capability");

    const os_gpu_capability_t *entry =
        os_gpu_capability_find(&merged, OS_GPU_CAP_DISPLAY);
    failures += check(entry && entry->status == OS_GPU_CAP_STATUS_SUPPORTED &&
                          entry->reason == OS_GPU_REASON_NONE,
                      "supported across layers stays supported");
    entry = os_gpu_capability_find(&merged, OS_GPU_CAP_OPENGL);
    failures += check(entry && entry->status == OS_GPU_CAP_STATUS_SUPPORTED,
                      "a userspace-only capability can be supported");
    entry = os_gpu_capability_find(&merged, OS_GPU_CAP_VULKAN);
    failures += check(entry && entry->status == OS_GPU_CAP_STATUS_UNSUPPORTED &&
                          entry->reason == OS_GPU_REASON_NOT_IMPLEMENTED,
                      "driver UNSUPPORTED overrides a userspace SUPPORTED claim");
    entry = os_gpu_capability_find(&merged, OS_GPU_CAP_RENDER_3D);
    failures += check(entry &&
                          entry->status == OS_GPU_CAP_STATUS_EXPERIMENTAL &&
                          entry->reason ==
                              OS_GPU_REASON_PARTIAL_IMPLEMENTATION,
                      "driver EXPERIMENTAL overrides userspace SUPPORTED");
    entry = os_gpu_capability_find(&merged, OS_GPU_CAP_VIDEO_DECODE);
    failures += check(entry && entry->status == OS_GPU_CAP_STATUS_UNSUPPORTED,
                      "driver UNSUPPORTED overrides userspace EXPERIMENTAL");
    entry = os_gpu_capability_find(&merged, OS_GPU_CAP_KMS_MODESET);
    failures += check(entry &&
                          entry->status == OS_GPU_CAP_STATUS_UNVERIFIED &&
                          entry->reason == OS_GPU_REASON_NOT_VALIDATED,
                      "a capability with no layer opinion stays UNVERIFIED");
    entry = os_gpu_capability_find(&merged, OS_GPU_CAP_SOFTWARE_FALLBACK);
    failures += check(entry && entry->status == OS_GPU_CAP_STATUS_SUPPORTED,
                      "platform fallback is merged");

    /* One UNVERIFIED layer makes the effective state UNVERIFIED until the
     * capability is validated; nothing defaults to SUPPORTED. */
    failures += check(os_gpu_capability_layer_set(
                          &extra, OS_GPU_CAP_OPENGL,
                          OS_GPU_CAP_STATUS_UNVERIFIED,
                          OS_GPU_REASON_NOT_VALIDATED, 0U, 0U) == 0,
                      "an unverified userspace claim is representable");
    const os_gpu_capability_layer_t *const layers_with_extra[] = {
        &driver, &extra,
    };
    failures += check(os_gpu_capability_merge(layers_with_extra, 2U,
                                              &merged) == 0,
                      "merge with an unverified layer");
    entry = os_gpu_capability_find(&merged, OS_GPU_CAP_OPENGL);
    failures += check(entry &&
                          entry->status == OS_GPU_CAP_STATUS_UNVERIFIED &&
                          entry->reason == OS_GPU_REASON_NOT_VALIDATED,
                      "UNVERIFIED dominates SUPPORTED");
    failures += check(os_gpu_capability_merge(0, 0, &merged) == 0 &&
                          os_gpu_capability_find(
                              &merged, OS_GPU_CAP_DISPLAY)
                                  ->status ==
                              OS_GPU_CAP_STATUS_UNVERIFIED,
                      "empty layer list yields the unverified default");
    failures += check(os_gpu_capability_merge(layers, 3U, 0) != 0 &&
                          os_gpu_capability_merge(0, 1U, &merged) != 0,
                      "merge rejects invalid arguments");

    /* Setting the same capability twice replaces it rather than duplicating. */
    uint32_t before = driver.count;
    failures += check(os_gpu_capability_layer_set(
                          &driver, OS_GPU_CAP_EDID,
                          OS_GPU_CAP_STATUS_EXPERIMENTAL,
                          OS_GPU_REASON_QEMU_ONLY, 0U, 0U) == 0 &&
                          driver.count == before,
                      "a duplicate capability update does not add a row");
    entry = os_gpu_capability_layer_find(&driver, OS_GPU_CAP_EDID);
    failures += check(entry &&
                          entry->status == OS_GPU_CAP_STATUS_EXPERIMENTAL,
                      "the duplicate capability update takes effect");
    failures += check(os_gpu_capability_status_name(
                          OS_GPU_CAP_STATUS_EXPERIMENTAL)[0] == 'e' &&
                          os_gpu_capability_reason_name(
                              OS_GPU_REASON_QEMU_ONLY)[0] == 'Q' &&
                          os_gpu_capability_name(OS_GPU_CAP_RENDER_3D)[0] == '3',
                      "status/reason/capability names are available");

    failures += check(os_gpu_device_state_transition_valid(
                          OS_GPU_DEVICE_STATE_DISCOVERED,
                          OS_GPU_DEVICE_STATE_BOUND) &&
                          os_gpu_device_state_transition_valid(
                              OS_GPU_DEVICE_STATE_BOUND,
                              OS_GPU_DEVICE_STATE_INITIALIZED) &&
                          os_gpu_device_state_transition_valid(
                              OS_GPU_DEVICE_STATE_INITIALIZED,
                              OS_GPU_DEVICE_STATE_DEGRADED) &&
                          os_gpu_device_state_transition_valid(
                              OS_GPU_DEVICE_STATE_FAILED,
                              OS_GPU_DEVICE_STATE_DISCOVERED),
                      "normal and recovery discovery transitions are allowed");
    failures += check(!os_gpu_device_state_transition_valid(
                          OS_GPU_DEVICE_STATE_DISCOVERED,
                          OS_GPU_DEVICE_STATE_INITIALIZED) &&
                          !os_gpu_device_state_transition_valid(
                              OS_GPU_DEVICE_STATE_INITIALIZED,
                              OS_GPU_DEVICE_STATE_BOUND) &&
                          !os_gpu_device_state_transition_valid(
                              OS_GPU_DEVICE_STATE_FAILED,
                              OS_GPU_DEVICE_STATE_INITIALIZED),
                      "recognized is not initialized and failed must re-enumerate");

    os_gpu_display_decision_t decision = os_gpu_display_choose(
        OS_GPU_DEVICE_STATE_INITIALIZED, 1, 1, 1);
    failures += check(decision.path == OS_GPU_DISPLAY_PATH_GPU_PROVIDER &&
                          !decision.fallback_active && decision.usable,
                      "an initialized ready provider owns the display");
    decision = os_gpu_display_choose(OS_GPU_DEVICE_STATE_FAILED, 0, 1, 1);
    failures += check(decision.path ==
                              OS_GPU_DISPLAY_PATH_FIRMWARE_FRAMEBUFFER &&
                          decision.fallback_active && decision.usable &&
                          decision.reason ==
                              OS_GPU_DISPLAY_REASON_GPU_INIT_FAILED,
                      "a failed GPU falls back to the firmware framebuffer");
    decision = os_gpu_display_choose(OS_GPU_DEVICE_STATE_FAILED, 0, 0, 1);
    failures += check(decision.path ==
                              OS_GPU_DISPLAY_PATH_SOFTWARE_FRAMEBUFFER &&
                          decision.fallback_active && decision.usable,
                      "without firmware the software framebuffer is used");
    decision = os_gpu_display_choose(OS_GPU_DEVICE_STATE_FAILED, 0, 0, 0);
    failures += check(decision.path == OS_GPU_DISPLAY_PATH_RECOVERY_ONLY &&
                          !decision.usable,
                      "no framebuffer path leaves recovery mode");
    decision = os_gpu_display_choose(OS_GPU_DEVICE_STATE_DEGRADED, 1, 1, 0);
    failures += check(decision.path ==
                              OS_GPU_DISPLAY_PATH_FIRMWARE_FRAMEBUFFER &&
                          decision.reason == OS_GPU_DISPLAY_REASON_GPU_DEGRADED,
                      "a degraded provider falls back with its reason");
    decision = os_gpu_display_choose(OS_GPU_DEVICE_STATE_DISCOVERED, 0, 1, 0);
    failures += check(decision.path ==
                              OS_GPU_DISPLAY_PATH_FIRMWARE_FRAMEBUFFER &&
                          decision.reason ==
                              OS_GPU_DISPLAY_REASON_GPU_NOT_BOUND,
                      "a recognized but unbound GPU leaves the framebuffer up");
    decision = os_gpu_display_choose(OS_GPU_DEVICE_STATE_INITIALIZED, 0, 1, 0);
    failures += check(decision.path ==
                              OS_GPU_DISPLAY_PATH_FIRMWARE_FRAMEBUFFER &&
                          decision.reason ==
                              OS_GPU_DISPLAY_REASON_PROVIDER_LOST,
                      "a lost provider reverts to the framebuffer");

    /* The default userspace profile is a recorded-evidence declaration, not a
     * "GL/Vulkan all supported" shortcut. */
    os_gpu_capability_layer_t default_userspace;
    failures += check(os_gpu_userspace_caps_default(&default_userspace) == 0 &&
                          os_gpu_userspace_caps_default(0) != 0,
                      "the default userspace layer loads");
    entry = os_gpu_capability_layer_find(&default_userspace,
                                         OS_GPU_CAP_OPENGL);
    failures += check(entry &&
                          entry->status == OS_GPU_CAP_STATUS_EXPERIMENTAL &&
                          entry->reason == OS_GPU_REASON_QEMU_ONLY,
                      "default OpenGL is experimental/QEMU-only");
    entry = os_gpu_capability_layer_find(&default_userspace,
                                         OS_GPU_CAP_OPENGLES);
    failures += check(entry &&
                          entry->status == OS_GPU_CAP_STATUS_UNVERIFIED,
                      "GLES without a direct runtime record is unverified");
    entry = os_gpu_capability_layer_find(&default_userspace,
                                         OS_GPU_CAP_VULKAN);
    failures += check(entry &&
                          entry->status == OS_GPU_CAP_STATUS_UNSUPPORTED,
                      "default Vulkan remains unsupported");
    entry = os_gpu_capability_layer_find(&default_userspace,
                                         OS_GPU_CAP_SOFTWARE_FALLBACK);
    failures += check(entry &&
                          entry->status == OS_GPU_CAP_STATUS_SUPPORTED,
                      "the software fallback is the supported baseline");

    if (failures) {
        fprintf(stderr, "GPU capability model: %d check(s) FAILED\n", failures);
        return 1;
    }
    puts("GPU capability model PASS");
    return 0;
}

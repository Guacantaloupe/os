#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/user/gpu_compat_table.h"

static int check(int condition, const char *name) {
    if (!condition) {
        fprintf(stderr, "FAILED: %s\n", name);
        return 1;
    }
    return 0;
}

static int stage_at_least(uint8_t a, uint8_t b) {
    int ra = os_gpu_compat_stage_progress_rank(a);
    int rb = os_gpu_compat_stage_progress_rank(b);
    if (ra < 0 || rb < 0) return 0;
    return ra >= rb;
}

int main(void) {
    int failures = 0;

    failures += check(os_gpu_compat_count() >= 12U,
                      "the compatibility table covers the planned families");
    failures += check(os_gpu_compat_table_consistent(),
                      "every table row is structurally consistent");
    for (uint32_t i = 0; i < os_gpu_compat_count(); ++i) {
        const os_gpu_compat_entry_t *entry = os_gpu_compat_at(i);
        failures += check(entry != 0 &&
                              os_gpu_compat_entry_consistent(entry),
                          "each row passes the consistency check");
        failures += check(entry->stages[OS_GPU_COMPAT_PHYSICAL] !=
                              OS_GPU_STAGE_HARDWARE_VERIFIED,
                          "no row claims physical-hardware validation");
        failures += check(entry->stages[OS_GPU_COMPAT_API_3D] !=
                              OS_GPU_STAGE_HARDWARE_VERIFIED,
                          "no row claims hardware-verified 3D");
    }
    failures += check(os_gpu_compat_at(os_gpu_compat_count()) == 0,
                      "out-of-range table lookup is rejected");

    const os_gpu_compat_entry_t *virtio =
        os_gpu_compat_by_pci(0x1AF4U, 0x1050U);
    failures += check(virtio != 0 &&
                          virtio->driver_id == OS_GPU_DRIVER_VIRTIO_GPU,
                      "VirtIO-GPU is found by PCI identity");
    failures += check(virtio &&
                          virtio->stages[OS_GPU_COMPAT_RECOGNITION] ==
                              OS_GPU_STAGE_QEMU_VERIFIED &&
                          virtio->stages[OS_GPU_COMPAT_BASIC_DISPLAY] ==
                              OS_GPU_STAGE_QEMU_VERIFIED &&
                          virtio->stages[OS_GPU_COMPAT_DESKTOP_ACCEL] ==
                              OS_GPU_STAGE_QEMU_VERIFIED,
                      "VirtIO-GPU has QEMU-verified recognition and display");
    failures += check(virtio &&
                          virtio->stages[OS_GPU_COMPAT_API_3D] ==
                              OS_GPU_STAGE_PARTIAL &&
                          virtio->stages[OS_GPU_COMPAT_APPLICATIONS] ==
                              OS_GPU_STAGE_PARTIAL &&
                          virtio->stages[OS_GPU_COMPAT_STABILITY] ==
                              OS_GPU_STAGE_PARTIAL,
                      "VirtIO-GPU 3D/app/stability stay partial");
    failures += check(virtio &&
                          virtio->stages[OS_GPU_COMPAT_PHYSICAL] ==
                              OS_GPU_STAGE_NOT_APPLICABLE,
                      "a virtual GPU makes no physical-hardware claim");

    const os_gpu_compat_entry_t *gop = 0;
    for (uint32_t i = 0; i < os_gpu_compat_count(); ++i) {
        if (os_gpu_compat_at(i)->driver_id == OS_GPU_DRIVER_UEFI_GOP)
            gop = os_gpu_compat_at(i);
    }
    failures += check(gop && gop->bus_kind == OS_GPU_BUS_UEFI_GOP &&
                          gop->stages[OS_GPU_COMPAT_BASIC_DISPLAY] ==
                              OS_GPU_STAGE_QEMU_VERIFIED &&
                          gop->stages[OS_GPU_COMPAT_API_3D] ==
                              OS_GPU_STAGE_NOT_IMPLEMENTED,
                      "the boot framebuffer is registered as fallback, not 3D");

    const os_gpu_compat_entry_t *amd21 =
        os_gpu_compat_by_pci(0x1002U, 0x73BFU);
    const os_gpu_compat_entry_t *amd31 =
        os_gpu_compat_by_pci(0x1002U, 0x744CU);
    failures += check(amd21 && amd31 &&
                          amd21->driver_id == OS_GPU_DRIVER_AMDGPU &&
                          amd21->stages[OS_GPU_COMPAT_RECOGNITION] ==
                              OS_GPU_STAGE_PROBE_ONLY &&
                          amd21->stages[OS_GPU_COMPAT_BASIC_DISPLAY] ==
                              OS_GPU_STAGE_NOT_IMPLEMENTED &&
                          amd21->stages[OS_GPU_COMPAT_PHYSICAL] ==
                              OS_GPU_STAGE_UNVERIFIED,
                      "AMD entries are probe/lease only, with no display driver");
    failures += check(amd31 &&
                          amd31->stages[OS_GPU_COMPAT_RECOGNITION] ==
                              OS_GPU_STAGE_PROBE_ONLY,
                      "Navi 31 is registered as a firmware-staging profile");

    const os_gpu_compat_entry_t *intel =
        os_gpu_compat_by_pci(0x8086U, 0xA7A8U);
    failures += check(intel &&
                          intel->driver_id == OS_GPU_DRIVER_I915 &&
                          intel->stages[OS_GPU_COMPAT_RECOGNITION] ==
                              OS_GPU_STAGE_PROBE_ONLY &&
                          intel->stages[OS_GPU_COMPAT_BASIC_DISPLAY] ==
                              OS_GPU_STAGE_NOT_IMPLEMENTED &&
                          strstr(intel->target_drivers, "xe") != 0,
                      "Intel is registered for i915/xe but remains probe-only");

    const os_gpu_compat_entry_t *nvidia =
        os_gpu_compat_by_pci(0x10DEU, 0x28A0U);
    failures += check(nvidia &&
                          nvidia->driver_id == OS_GPU_DRIVER_NOUVEAU &&
                          nvidia->stages[OS_GPU_COMPAT_RECOGNITION] ==
                              OS_GPU_STAGE_PROBE_ONLY &&
                          nvidia->stages[OS_GPU_COMPAT_BASIC_DISPLAY] ==
                              OS_GPU_STAGE_NOT_IMPLEMENTED &&
                          strstr(nvidia->target_drivers, "nova") != 0,
                      "NVIDIA is registered for nouveau/nova but probe-only");

    const os_gpu_compat_entry_t *panfrost =
        os_gpu_compat_by_dt("arm,mali-midgard");
    const os_gpu_compat_entry_t *panthor =
        os_gpu_compat_by_dt("arm,mali-valhall-csf");
    const os_gpu_compat_entry_t *adreno =
        os_gpu_compat_by_dt("qcom,adreno");
    const os_gpu_compat_entry_t *vc4 =
        os_gpu_compat_by_dt("brcm,bcm2835-vc4");
    const os_gpu_compat_entry_t *v3d =
        os_gpu_compat_by_dt("brcm,bcm2711-v3d");
    const os_gpu_compat_entry_t *tegra =
        os_gpu_compat_by_dt("nvidia,tegra20-gr3d");
    failures += check(panfrost && panthor && adreno && vc4 && v3d && tegra,
                      "all planned device-tree families are registered");
    const os_gpu_compat_entry_t *arm_entries[] = {
        panfrost, panthor, adreno, vc4, v3d, tegra,
    };
    for (unsigned i = 0; i < sizeof(arm_entries) / sizeof(arm_entries[0]); ++i) {
        failures += check(arm_entries[i] &&
                              arm_entries[i]->bus_kind ==
                                  OS_GPU_BUS_PLATFORM_DT &&
                              arm_entries[i]
                                      ->stages[OS_GPU_COMPAT_RECOGNITION] ==
                                  OS_GPU_STAGE_NOT_IMPLEMENTED &&
                              arm_entries[i]
                                      ->stages[OS_GPU_COMPAT_BASIC_DISPLAY] ==
                                  OS_GPU_STAGE_NOT_IMPLEMENTED &&
                              arm_entries[i]
                                      ->stages[OS_GPU_COMPAT_PHYSICAL] ==
                                  OS_GPU_STAGE_UNVERIFIED,
                          "a device-tree family without a driver is not claimed");
    }
    failures += check(os_gpu_compat_by_dt("arm,mali-bifrost") == 0 &&
                          os_gpu_compat_by_dt("not,a-gpu") == 0,
                      "unknown device-tree compatible strings are not matched");
    failures += check(os_gpu_compat_by_pci(0x1AF4U, 0x1051U) == 0 &&
                          os_gpu_compat_by_pci(0, 0) == 0,
                      "unknown PCI IDs are not matched");
    failures += check(os_gpu_compat_by_name(
                          "VirtIO-GPU (QEMU virtio-gpu-pci / virtio-gpu-gl-pci)") ==
                          virtio,
                      "lookup by name returns the same row");
    failures += check(os_gpu_compat_by_name("no such GPU") == 0 &&
                          os_gpu_compat_by_name(0) == 0,
                      "unknown names are rejected");

    for (uint32_t i = 0; i < os_gpu_compat_count(); ++i) {
        const os_gpu_compat_entry_t *entry = os_gpu_compat_at(i);
        if (entry->driver_id != OS_GPU_DRIVER_VIRTIO_GPU)
            failures += check(
                entry->stages[OS_GPU_COMPAT_API_3D] ==
                    OS_GPU_STAGE_NOT_IMPLEMENTED ||
                    entry->stages[OS_GPU_COMPAT_API_3D] ==
                        OS_GPU_STAGE_UNVERIFIED,
                "only the VirtIO reference driver has a 3D API path");
    }
    failures += check(!stage_at_least(OS_GPU_STAGE_PROBE_ONLY,
                                     OS_GPU_STAGE_PARTIAL),
                      "probe-only is not partial or better");
    failures += check(stage_at_least(OS_GPU_STAGE_QEMU_VERIFIED,
                                     OS_GPU_STAGE_PARTIAL),
                      "stage ordering is monotonic");

    if (failures) {
        fprintf(stderr, "GPU compat table: %d check(s) FAILED\n", failures);
        return 1;
    }
    puts("GPU compat table PASS");
    return 0;
}

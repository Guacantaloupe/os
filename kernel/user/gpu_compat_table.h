#ifndef OS_GPU_COMPAT_TABLE_H
#define OS_GPU_COMPAT_TABLE_H

/*
 * GPU driver-family and device compatibility table.
 *
 * One row is one driver family target (or an existing device-specific path).
 * The stage columns are deliberately separate: recognition is not basic
 * display, basic display is not desktop acceleration, desktop acceleration is
 * not a 3D API, an API probe is not application compatibility, and neither is
 * stability or physical-hardware validation.
 *
 * A row only claims what the repository can show evidence for. Families with
 * no native driver are recorded with NOT_IMPLEMENTED stages so the UI can
 * explain the gap instead of hiding it. QEMU evidence is not physical
 * hardware validation; the PHYSICAL column stays UNVERIFIED/NOT_APPLICABLE
 * until a physical board record exists.
 */

#include <stdint.h>
#include "../include/abi/gpu_info.h"

static inline const char *os_gpu_compat_stage_name(uint8_t stage) {
    switch (stage) {
    case 0: return "not implemented";
    case 1: return "probe only";
    case 2: return "partial";
    case 3: return "implemented, unverified";
    case 4: return "QEMU verified";
    case 5: return "hardware verified";
    case 6: return "not applicable";
    case 7: return "unverified";
    default: return "invalid";
    }
}

enum {
    OS_GPU_STAGE_NOT_IMPLEMENTED = 0,
    OS_GPU_STAGE_PROBE_ONLY = 1,
    OS_GPU_STAGE_PARTIAL = 2,
    OS_GPU_STAGE_IMPLEMENTED_UNVERIFIED = 3,
    OS_GPU_STAGE_QEMU_VERIFIED = 4,
    OS_GPU_STAGE_HARDWARE_VERIFIED = 5,
    OS_GPU_STAGE_NOT_APPLICABLE = 6,
    OS_GPU_STAGE_UNVERIFIED = 7,
};

enum {
    OS_GPU_COMPAT_RECOGNITION = 0,
    OS_GPU_COMPAT_BASIC_DISPLAY,
    OS_GPU_COMPAT_DESKTOP_ACCEL,
    OS_GPU_COMPAT_API_3D,
    OS_GPU_COMPAT_APPLICATIONS,
    OS_GPU_COMPAT_STABILITY,
    OS_GPU_COMPAT_PHYSICAL,
    OS_GPU_COMPAT_STAGE_COUNT,
};

typedef struct {
    const char *name;
    uint8_t bus_kind;
    uint16_t vendor_id;
    uint16_t device_id;
    const char *dt_compatible;
    uint8_t driver_id;
    const char *target_drivers;
    uint8_t stages[OS_GPU_COMPAT_STAGE_COUNT];
    const char *evidence;
    const char *limitations;
} os_gpu_compat_entry_t;

static const os_gpu_compat_entry_t os_gpu_compat_entries[] = {
    {
        "UEFI GOP / boot framebuffer",
        OS_GPU_BUS_UEFI_GOP, 0, 0, 0,
        OS_GPU_DRIVER_UEFI_GOP, "uefi-gop / simple-framebuffer",
        {
            OS_GPU_STAGE_QEMU_VERIFIED,       /* recognition */
            OS_GPU_STAGE_QEMU_VERIFIED,       /* basic display */
            OS_GPU_STAGE_NOT_APPLICABLE,      /* desktop acceleration */
            OS_GPU_STAGE_NOT_IMPLEMENTED,     /* 3D API */
            OS_GPU_STAGE_QEMU_VERIFIED,       /* applications via software */
            OS_GPU_STAGE_PARTIAL,             /* stability */
            OS_GPU_STAGE_NOT_APPLICABLE,      /* physical */
        },
        "Limine linear framebuffer, software compositor; x86-64 UEFI boot",
        "No modesetting, connector control, acceleration or hardware validation. "
        "The firmware framebuffer is the fallback when a GPU initializes or "
        "fails; it is not a GPU driver."
    },
    {
        "VirtIO-GPU (QEMU virtio-gpu-pci / virtio-gpu-gl-pci)",
        OS_GPU_BUS_PCI, 0x1AF4, 0x1050, 0,
        OS_GPU_DRIVER_VIRTIO_GPU, "virtio-gpu",
        {
            OS_GPU_STAGE_QEMU_VERIFIED,       /* recognition */
            OS_GPU_STAGE_QEMU_VERIFIED,       /* basic display */
            OS_GPU_STAGE_QEMU_VERIFIED,       /* desktop acceleration */
            OS_GPU_STAGE_PARTIAL,             /* 3D API */
            OS_GPU_STAGE_PARTIAL,             /* applications */
            OS_GPU_STAGE_PARTIAL,             /* stability */
            OS_GPU_STAGE_NOT_APPLICABLE,      /* virtual device */
        },
        "docs/graphics.md; docs/evidence/linux-blender-headless; "
        "x86-64 and AArch64 QEMU 2D present; virgl EGL/GL and dmabuf records",
        "Desktop scene is still CPU-rendered and presented through the 2D "
        "path. virgl OpenGL is partial: no Vulkan/Venus, no general depth/MRT "
        "pipeline, no media codecs, no hardware cursor, no VSync/page flip. "
        "Blender headless and Wayland GUI probes pass; Krita hardware GL is "
        "blocked. Hotplug/reset evidence is simulation/QEMU, not physical."
    },
    {
        "AMD Navi 21 (1002:73BF, e.g. RX 6800/6900 class)",
        OS_GPU_BUS_PCI, 0x1002, 0x73BF, 0,
        OS_GPU_DRIVER_AMDGPU, "amdgpu",
        {
            OS_GPU_STAGE_PROBE_ONLY,          /* recognition */
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_UNVERIFIED,          /* no AMD board */
        },
        "kernel/user/amd_gpu_lease.c; docs/amd-gpu-lease.md; "
        "docs/amd-navi31-gart-plan.md",
        "Only the opt-in lease/preflight profile exists: read-only BAR5, "
        "IP-discovery read and IOMMU mapping. No display, command submission, "
        "firmware execution, PSP start or 3D driver."
    },
    {
        "AMD Navi 31 (1002:744C, e.g. RX 7900 class)",
        OS_GPU_BUS_PCI, 0x1002, 0x744C, 0,
        OS_GPU_DRIVER_AMDGPU, "amdgpu",
        {
            OS_GPU_STAGE_PROBE_ONLY,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_UNVERIFIED,
        },
        "docs/amd-navi31-psp-*.md; kernel/user/amd_navi31_psp_*.c",
        "Pinned PSP 13.0 firmware is staged and planned, not started. No "
        "amdgpu initialization, modeset, GART/VRAM manager or rendering."
    },
    {
        "Intel Raptor Lake-P UHD (8086:A7A8)",
        OS_GPU_BUS_PCI, 0x8086, 0xA7A8, 0,
        OS_GPU_DRIVER_I915, "i915, xe",
        {
            OS_GPU_STAGE_PROBE_ONLY,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_UNVERIFIED,
        },
        "kernel/user/gpu_pci_probe.c; docs/intel-guc-*.md; "
        "kernel/src/drivers/intel_i915_ggtt.c",
        "PCI/BAR probe and GuC 70.44.1 firmware preflight/staging/GGTT-PTE "
        "experiments only. No GT/display ownership, GuC upload/start, modeset "
        "or render path. No Intel GPU was present in the recorded environment."
    },
    {
        "NVIDIA RTX 4060 Laptop / AD107 (10DE:28A0)",
        OS_GPU_BUS_PCI, 0x10DE, 0x28A0, 0,
        OS_GPU_DRIVER_NOUVEAU, "nouveau, nova",
        {
            OS_GPU_STAGE_PROBE_ONLY,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_UNVERIFIED,
        },
        "kernel/user/gpu_pci_probe.c; kernel/user/nvidia_gsp_*.c; "
        "docs/nvidia-gsp-dma-staging.md",
        "PMC identity probe and 620.85.02 GSP/UCODES staging plans only. Bus "
        "Master remains off and GSP is not booted. The host PnP inventory "
        "lists the device, but the OS does not initialize or drive it. "
        "Nouveau and Nova are both future targets; no driver code yet."
    },
    {
        "ARM Mali Midgard/Bifrost (device-tree)",
        OS_GPU_BUS_PLATFORM_DT, 0, 0, "arm,mali-midgard",
        OS_GPU_DRIVER_PANFROST, "panfrost",
        {
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_UNVERIFIED,
        },
        "No Panfrost driver or device-tree GPU binding in this tree",
        "Planned driver family only. Also covers 'arm,mali-bifrost' and "
        "'arm,mali-t604' bindings; no DT node scan, SMMU, clock/power domain "
        "or render node exists."
    },
    {
        "ARM Mali Valhall / CSF (device-tree)",
        OS_GPU_BUS_PLATFORM_DT, 0, 0, "arm,mali-valhall-csf",
        OS_GPU_DRIVER_PANTHOR, "panthor",
        {
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_UNVERIFIED,
        },
        "No Panthor driver or CSF firmware path in this tree",
        "Planned driver family only. Requires CSF firmware loading, SMMU and "
        "a GPU scheduler; none exists."
    },
    {
        "Qualcomm Adreno (device-tree)",
        OS_GPU_BUS_PLATFORM_DT, 0, 0, "qcom,adreno",
        OS_GPU_DRIVER_MSM, "freedreno, msm",
        {
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_UNVERIFIED,
        },
        "No MSM/Adreno driver or MDSS/DSI path in this tree",
        "Planned Freedreno/MSM family only. No device-tree GPU binding, "
        "interconnect/clock/power-domain or firmware path."
    },
    {
        "Broadcom VC4 (device-tree)",
        OS_GPU_BUS_PLATFORM_DT, 0, 0, "brcm,bcm2835-vc4",
        OS_GPU_DRIVER_VC4, "vc4",
        {
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_UNVERIFIED,
        },
        "No VC4 driver or Raspberry Pi firmware mailbox path in this tree",
        "Planned driver family only."
    },
    {
        "Broadcom V3D (device-tree)",
        OS_GPU_BUS_PLATFORM_DT, 0, 0, "brcm,bcm2711-v3d",
        OS_GPU_DRIVER_V3D, "v3d",
        {
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_UNVERIFIED,
        },
        "No V3D driver or VPU/MMU path in this tree",
        "Planned driver family only. Also covers 'brcm,bcm2712-v3d'."
    },
    {
        "NVIDIA Tegra GPU (device-tree)",
        OS_GPU_BUS_PLATFORM_DT, 0, 0, "nvidia,tegra20-gr3d",
        OS_GPU_DRIVER_TEGRA, "tegra",
        {
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_NOT_IMPLEMENTED,
            OS_GPU_STAGE_UNVERIFIED,
        },
        "No Tegra host1x/GPU driver or power-domain path in this tree",
        "Planned driver family only."
    },
};

#define OS_GPU_COMPAT_COUNT \
    ((uint32_t)(sizeof(os_gpu_compat_entries) / sizeof(os_gpu_compat_entries[0])))

static inline uint32_t os_gpu_compat_count(void) { return OS_GPU_COMPAT_COUNT; }

static inline const os_gpu_compat_entry_t *os_gpu_compat_at(uint32_t index) {
    if (index >= OS_GPU_COMPAT_COUNT) return 0;
    return &os_gpu_compat_entries[index];
}

static inline const os_gpu_compat_entry_t *os_gpu_compat_by_name(
    const char *name) {
    if (!name) return 0;
    for (uint32_t i = 0; i < OS_GPU_COMPAT_COUNT; ++i) {
        const char *a = os_gpu_compat_entries[i].name;
        const char *b = name;
        while (*a && *b && *a == *b) {
            ++a;
            ++b;
        }
        if (*a == *b) return &os_gpu_compat_entries[i];
    }
    return 0;
}

static inline const os_gpu_compat_entry_t *os_gpu_compat_by_pci(
    uint16_t vendor_id, uint16_t device_id) {
    if (!vendor_id || !device_id) return 0;
    for (uint32_t i = 0; i < OS_GPU_COMPAT_COUNT; ++i) {
        const os_gpu_compat_entry_t *entry = &os_gpu_compat_entries[i];
        if (entry->bus_kind == OS_GPU_BUS_PCI &&
            entry->vendor_id == vendor_id && entry->device_id == device_id)
            return entry;
    }
    return 0;
}

static inline const os_gpu_compat_entry_t *os_gpu_compat_by_dt(
    const char *compatible) {
    if (!compatible) return 0;
    for (uint32_t i = 0; i < OS_GPU_COMPAT_COUNT; ++i) {
        const os_gpu_compat_entry_t *entry = &os_gpu_compat_entries[i];
        if (entry->bus_kind != OS_GPU_BUS_PLATFORM_DT ||
            !entry->dt_compatible)
            continue;
        const char *a = entry->dt_compatible;
        const char *b = compatible;
        while (*a && *b && *a == *b) {
            ++a;
            ++b;
        }
        if (*a == *b) return entry;
    }
    return 0;
}

static inline int os_gpu_compat_stage_progress_rank(uint8_t stage) {
    switch (stage) {
    case OS_GPU_STAGE_NOT_IMPLEMENTED: return 0;
    case OS_GPU_STAGE_PROBE_ONLY: return 1;
    case OS_GPU_STAGE_PARTIAL: return 2;
    case OS_GPU_STAGE_IMPLEMENTED_UNVERIFIED: return 3;
    case OS_GPU_STAGE_QEMU_VERIFIED: return 4;
    case OS_GPU_STAGE_HARDWARE_VERIFIED: return 5;
    default: return -1; /* NOT_APPLICABLE / UNVERIFIED are not progress */
    }
}

/* Structural invariants used by the host test and by UI code that must not
 * render a table row as verified when its data is inconsistent. */
static inline int os_gpu_compat_entry_consistent(
    const os_gpu_compat_entry_t *entry) {
    if (!entry || !entry->name || !entry->target_drivers || !entry->driver_id ||
        entry->driver_id > OS_GPU_DRIVER_NVIDIA_STAGING_STUB)
        return 0;
    if (entry->bus_kind == OS_GPU_BUS_PCI) {
        if (!entry->vendor_id || !entry->device_id) return 0;
    } else if (entry->bus_kind == OS_GPU_BUS_PLATFORM_DT) {
        if (!entry->dt_compatible) return 0;
    } else if (entry->bus_kind != OS_GPU_BUS_UEFI_GOP) {
        return 0;
    }
    for (uint32_t i = 0; i < OS_GPU_COMPAT_STAGE_COUNT; ++i) {
        if (entry->stages[i] > OS_GPU_STAGE_UNVERIFIED) return 0;
    }
    /* Any claimed runtime stage needs recognition to at least the same
     * evidence level, except the firmware-framebuffer row which recognizes
     * itself as UEFI GOP. */
    int recognition =
        os_gpu_compat_stage_progress_rank(entry->stages[OS_GPU_COMPAT_RECOGNITION]);
    for (uint32_t i = OS_GPU_COMPAT_BASIC_DISPLAY;
         i <= OS_GPU_COMPAT_STABILITY; ++i) {
        int stage = os_gpu_compat_stage_progress_rank(entry->stages[i]);
        if (stage >= 0 && stage >= (int)OS_GPU_STAGE_QEMU_VERIFIED &&
            recognition < (int)OS_GPU_STAGE_QEMU_VERIFIED)
            return 0;
    }
    /* Hardware verified requires every functional stage to be at least
     * QEMU verified (or explicitly not applicable). */
    if (entry->stages[OS_GPU_COMPAT_PHYSICAL] ==
        OS_GPU_STAGE_HARDWARE_VERIFIED) {
        for (uint32_t i = 0; i <= OS_GPU_COMPAT_STABILITY; ++i) {
            int stage = os_gpu_compat_stage_progress_rank(entry->stages[i]);
            if (stage >= 0 && stage < (int)OS_GPU_STAGE_QEMU_VERIFIED)
                return 0;
        }
    }
    return 1;
}

static inline int os_gpu_compat_table_consistent(void) {
    for (uint32_t i = 0; i < OS_GPU_COMPAT_COUNT; ++i) {
        if (!os_gpu_compat_entry_consistent(&os_gpu_compat_entries[i]))
            return 0;
        for (uint32_t j = i + 1U; j < OS_GPU_COMPAT_COUNT; ++j) {
            const os_gpu_compat_entry_t *a = &os_gpu_compat_entries[i];
            const os_gpu_compat_entry_t *b = &os_gpu_compat_entries[j];
            if (a->bus_kind == OS_GPU_BUS_PCI && b->bus_kind == OS_GPU_BUS_PCI &&
                a->vendor_id == b->vendor_id && a->device_id == b->device_id)
                return 0;
        }
    }
    return 1;
}

#endif

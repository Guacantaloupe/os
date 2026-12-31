# Hardware Support Matrix

Status snapshot: 2026-12-06. This matrix describes what the current OS can
actually initialize and use, based on integrated code and recorded runtime
evidence. A PCI probe, source checkout, package generator, ABI, or successful
compile alone does not count as a working device driver.

## Status meanings

- **Working, limited**: an OS path is integrated and has runtime evidence for
  the stated narrow device or emulator profile. This is not a promise of broad
  physical-device coverage.
- **Implementation present, unverified**: relevant driver or protocol code is
  present, but end-to-end device initialization/use has not been verified.
- **Framework or probe only**: enumeration, parsing, packaging, or compatibility
  plumbing exists; the device is not yet usable as a complete OS device.
- **Not implemented**: no usable OS driver/service path was found.

## Platform, buses, and storage

| Hardware | Current status | Evidence and limits |
|---|---|---|
| Intel/AMD CPUs | Working as generic x86-64 targets in the boot path; vendor-specific feature support is not established. AArch64 is a separate target. | `kernel/src/smp.c`; emulator evidence does not establish coverage across physical CPU generations. |
| APIC, x2APIC, I/O APIC | xAPIC and one I/O APIC have a working path; x2APIC and multiple-I/O-APIC support are missing/limited. | `kernel/src/arch/x86_64/apic.c`, ACPI MADT parser. |
| ACPI | Partial implementation; table parsing, ACPICA OSL, and selected events work, but general device enumeration and system power states are incomplete. | `kernel/src/arch/*/acpi*`, `kernel/src/arch/*/acpica*`. |
| HPET, TSC, RTC | TSC calibration and CMOS RTC read are implemented on x86-64; AArch64 has architectural timer/PL031 paths. HPET is not implemented. | `kernel/src/arch/x86_64/apic.c`, `kernel/src/arch/x86_64/rtc.c`, AArch64 timer/PL031 code. |
| PCI/PCIe | Restricted x86 enumeration, BAR, and interrupt paths exist; AArch64 ECAM support is narrower. PCIe hotplug and broad platform coverage are incomplete. | `kernel/src/arch/x86_64/pci*`, `kernel/src/arch/aarch64/pci*`. |
| IOMMU and DMA | x86 Intel VT-d remains the preferred backend and has QEMU-path evidence with current topology limits. AMD-Vi supports either the original narrow segment-0 IVHD 0x11 DEV_ALL topology or a QEMU-style matching IVHD 0x10/0x11 pair with exact requester-select scopes, validated flags/features, EFR2=0, matching PCI capability/MMIO base, and cold disabled hardware state. It installs 65,536 default-deny DTEs, per-requester four-level DMA page tables, bounded command/event queues, and completion/drain invalidations; domain creation is restricted to enumerated requester scopes and current PCI/ACS checks. Unsupported ranges, aliases, ambiguous units, and unknown layouts reject DMA. x86-64 kernel and AMD-Vi code compile/link; QEMU and AMD hardware DMA execution are unverified. AArch64 SMMUv3 is not validated as a general driver path. | `kernel/src/iommu/vtd.c`, `kernel/src/iommu/amdvi.c`, `kernel/src/iommu/dma.c`, `kernel/src/obj/device.c`. |
| GPIO, I²C, SPI, SMBus | Not implemented as general controller/bus drivers. | No integrated controller stack found. |
| UART | Working for PC serial on x86-64 and PL011 on supported AArch64 boards/emulators. This does not cover arbitrary USB/PCI serial adapters. | `kernel/src/arch/x86_64/serial.c`, `kernel/src/arch/aarch64/serial.c`. |
| USB 2.0, hubs, HID, printer class | EHCI and CherryUSB host/protocol code are present; end-to-end controller enumeration is not currently established for the general device set. USB HID/printer code is therefore not broad plug-and-play support. | `kernel/user/cherryusb_host_service.c`, `kernel/user/cherryusb_printer_class.c`, `docs/third-party-integration.md`. |
| USB 3.x, USB 4, Thunderbolt, Type-C/PD | Not implemented as supported OS controller/negotiation paths. xHCI and Type-C/PD support are absent. | No integrated controller or power-delivery path found. |
| NVMe | Narrow x86 QEMU test/read-write path exists; AArch64 driver code is present without runtime acceptance. This is not general physical-drive certification. | `kernel/user/nvme_read_test.c`, `kernel/user/nvme_block_aarch64.c`. |
| SATA/AHCI | Ring-3 AHCI DMA path has limited QEMU evidence, including read-only mount coverage; physical AHCI device coverage is unverified. | `kernel/user/ahci_dma_test.c`. |
| SCSI, RAID, Intel VMD | No general native stack. A limited Windows Storport compatibility subset is not a complete SCSI/RAID/VMD implementation. | Windows driver compatibility code and `docs/windows-driver-reimpl-integration.md`. |
| eMMC, SD/SDXC | Not implemented; no general MMC/SDHCI driver path found. | — |
| USB mass storage, UAS | CherryUSB MSC source is present, but the OS host service does not publish it as a usable block device; UAS is not implemented. | `kernel/user/cherryusb_host_service.c`, `docs/third-party-integration.md`. |

## Graphics, networking, audio, and input

Status addendum (2026-12-31): a vendor-neutral GPU device/capability query ABI
and capability-merge model were added, and the VirtIO-GPU reference provider
now answers it with separate 2D/3D/Vulkan/media/reset/power claims and
limitation reasons. Device discovery distinguishes recognized, bound,
initialized, degraded and failed, and the fallback model keeps the firmware
framebuffer/software path when a GPU is not initialized. This adds no native
Intel/AMD/NVIDIA/ARM driver support and no physical-hardware evidence; the
compatibility table records those families as probe-only, not implemented or
unverified. See [gpu-foundation.md](gpu-foundation.md).

AMD Navi 31's opt-in lease now includes syscall 88 for a fixed, validated
10 KiB IP Discovery TMR read at `VRAM - 64 KiB`. The kernel requires a sealed
device-read-only DMA lease, MSE on, BME off, and no writable BAR alias. BAR5
pages are checked against PMM/protected ranges and both MSI-X table/PBA; the
kernel drops the scheduler lock for the bounded read and revalidates the exact
capability-bound lease. The TMR syscall is x86-64 only; AArch64 has no
read-only kernel MMIO mapper and does not expose it. The Navi 21 profile skips
this Navi 31-only operation. For Navi 31, userspace parses the validated IP
Discovery v4 topology into a typed snapshot of the IP/GC table headers and
checksums, dies, bounded IP records, GC/MMHUB instance 0, and a derived
`gmc_v11_0` GMC view; no parsed base is programmed into hardware. Both AMD
lease profiles compile, and only those profiles were built for this milestone,
but no AMD device runtime validation has been performed. No vendor GPU
firmware has been started, no GMC/GART or ring is initialized, and no native
3D acceleration is available.

| Hardware | Current status | Evidence and limits |
|---|---|---|
| Firmware framebuffer | Working as a boot-provided linear framebuffer with software composition. No general modesetting or connector control. | `kernel/src/display/framebuffer.c`. |
| VirtIO-GPU | x86-64 2D present works in QEMU through the compositor-provider handoff and first 1280x800 frame. The opt-in `virtio-gpu-gl-pci` driver passes QEMU 3D self-tests (clear/upload/blit, TGSI shaders, indexed draw, two textures, UBO, viewport/scissor/blend/culling/alpha test) and reads the VIRGL and VIRGL2 capset blobs; rendering remains CPU-based by default and there is no userspace 3D API, DRM/virgl, Mesa virgl/Venus, depth/stencil or MRT support. Physical monitor behavior, mode changes, and failure recovery are not validated. | `kernel/user/virtio_gpu_2d.c`, `kernel/include/abi/gpu_output.h`, `docs/graphics.md`. |
| Intel, AMD, NVIDIA GPUs | Native GPU support is not working yet. Intel has GuC 70.44.1 CSS preflight, an offline WOPCM plan, opt-in CPU-only firmware staging, an opt-in sealed device-read-only IOMMU DMA lease that re-hashes the CSS+uKernel image and proves the exact live IOVA/object with `SYS_DEVICE_DMA_VERIFY`, and a kernel plan that rechecks CSS/hash, computes WOPCM, and reads GGTT geometry. The DMA lease uses exact PCI `read,dma` with no BAR/MMIO authority; it does not write arbitrary GGTT PTEs, program WOPCM or GPU MMIO, enable Bus Master, upload/start GuC, or render, and it is not in the default image. Execution remains blocked on display/GT ownership, an upload/start path, WOPCM size/lock and GuC offset are observed through a fixed-register query, but the OS has no ownership or programming path for that state, and absent reset/interrupt paths; a separate capability-gated kernel path installs and removes only the exact reserved 84 GGTT PTEs for that sealed object, leaving no PTE behind. GuC is not uploaded or executed. AMD Navi 31 uses the pinned 272,400-byte PSP 13.0 v2.0 image; preflight, CPU-only staging, DMA staging, and boot-stage planning profiles validate the full six-entry firmware table and SHA-256. The optional DMA service prepares SysDrv and SOS in separate 1 MiB slots in a sealed 2 MiB broker object; endpoint protocol v3 reports the aligned IOVA base and packed component sizes. The mapping is device-read-only; the default image excludes it. The opt-in boot-stage planner additionally proves the live read-only DMA lease in the kernel, observes only the pinned `C2PMSG_35/36/58/81` status dwords, and records the upstream SysDrv-then-SOS command values and bounded wait budgets. Its execution gate stays closed because the IOMMU IOVA is not a proven PSP-visible GPU MC firmware-primary address and Navi 31 ownership/reset/Bus Master transition authority is absent. No AMD hardware is present, Bus Master stays disabled, no PSP command is sent, and the PSP/GPU is not started. NVIDIA's 620.85.02 GSP/UCODES/AD102 images and boot assets pass bounded parsing; its optional service prepares sealed read-only DMA payloads and a CPU-only SEC2 handoff plan. Load and unload mailbox values follow their distinct upstream roles. The optional service also derives the exact device's SEC2 ucode fuse version through a read-only kernel accessor that returns no raw MMIO, after preparing and sealing its read-only DMA lease; the kernel may set only MSE inside that exact accessor if clear, while the service keeps no PCI-write right. That source-derived value selects a booter signature and is not signature authentication. The WPR metadata object, trusted framebuffer placement, SEC2 MMIO/reset authority, and GPU ownership are still missing. No path boots vendor firmware or provides rendering; modesetting, GPU memory management, command submission, fault recovery, and 3D acceleration are absent. `.ko`/`.sys` compatibility remains separate and does not count as native GPU support. | `kernel/user/intel_guc_upload_stage.c`, `kernel/user/intel_guc_dma_stage.c`, `kernel/user/intel_guc_layout_preflight.c`, `docs/intel-guc-dma-staging.md`, `kernel/src/drivers/intel_i915_ggtt.c`, `kernel/src/obj/device.c`, `kernel/user/amd_navi31_psp_layout.h`, `kernel/user/amd_navi31_psp_preflight.c`, `kernel/user/amd_navi31_psp_stage.c`, `kernel/user/amd_navi31_psp_dma_stage.c`, `kernel/user/amd_navi31_psp_boot.c`, `docs/amd-navi31-psp-boot.md`, `kernel/user/amd_gpu_lease.c`, `kernel/user/nvidia_gsp_dma_stage.c`, `kernel/user/nvidia_gsp_boot_prepare.h`, `kernel/user/nvidia_gsp_boot_handoff.h`, `kernel/src/iommu/amdvi.c`, `docs/framebuffer-pci-bar-association.md`, `docs/graphics.md`. |
| HDMI, DisplayPort, DisplayLink | No native connector/modesetting support or integrated DisplayLink path. The firmware framebuffer only displays the mode configured before OS takeover. | `docs/graphics.md`. |
| Ethernet | Intel e1000/e1000e has a limited x86-64 QEMU path with receive/DHCP evidence. This is not broad Intel/Realtek/Broadcom/Marvell/Aquantia support. | `kernel/src/net/e1000.c`, `kernel/src/net/lwip_port.c`. |
| Wi-Fi and Bluetooth | No integrated Intel/Realtek/Qualcomm/MediaTek/Broadcom Wi-Fi path, general Bluetooth controller/protocol service, or Bluetooth HID path. | `docs/system-settings.md`, `docs/third-party-integration.md`. |
| Audio | VirtIO-Sound single-stream output code exists but is not broadly verified; physical HDA, USB Audio, SoundWire, and audio DSP support are absent. | `kernel/user/virtio_sound_output.c`, `docs/audio.md`. |
| PS/2 keyboard/mouse | Working limited x86-64 i8042 input path. | `kernel/src/input/keyboard.c`. |
| USB HID/touch | HID report parsing exists; select touch input paths have emulator/protocol evidence, but broad USB controller/device runtime coverage remains incomplete. Touchpad gestures and physical-device coverage are incomplete. | `kernel/user/cherryusb_host_service.c`, `docs/third-party-integration.md`. |
| I²C HID, stylus/tablet, game controllers, UVC cameras | Not implemented as usable OS device services. | No integrated device paths found. |
| IPP printing, eSCL scanning | IPP and eSCL are not implemented. USB Printer Class transport and a restricted submission ABI exist, without a complete print service. Scanner support is absent. | `kernel/user/cherryusb_printer_class.c`, `kernel/include/abi/usb_printer.h`, `docs/usb-printing.md`. |

## Security, sensors, and power management

| Hardware | Current status | Evidence and limits |
|---|---|---|
| Hardware random source | Native kernel RNG mixes boot entropy with available x86 RDSEED/RDRAND or AArch64 RNDR sources and fails closed when entropy is insufficient. | `kernel/src/rng.c`. |
| TPM 2.0, smart cards, NFC, readers | No integrated TPM command service, CCID/PCSC, NFC, or general reader service. USB mass-storage source code does not establish a working card-reader path. | No complete OS device paths found. |
| Intel/AMD NPU | Not implemented. | No NPU device ABI/driver path found. |
| Sensors, battery, charging, thermal management | Not implemented as general device/policy services. ACPI parsing does not by itself provide battery, thermal-zone, or fan control. | `docs/system-settings.md`. |
| Display brightness, CPU/GPU frequency control | Not implemented. Timer calibration and GPU output are not power/performance controls. | No integrated backlight/cpufreq/gpu-frequency policy path found. |
| Sleep, hibernate, wake | Not implemented as system power transitions; ACPI sleep entry returns unsupported. | `kernel/src/arch/x86_64/acpica_osl.c`, `kernel/src/arch/aarch64/acpica_osl.c`. |
| Hotplug | Some EHCI/USB hub connection-change handling exists in code, but USB runtime verification is incomplete. General PCI/device hotplug and safe removal are not implemented. | CherryUSB EHCI source; `docs/system-settings.md`. |

## Driver compatibility is optional

Linux `.ko` and Windows `.sys` compatibility are optional, capability-limited
driver execution paths. They are not prerequisites for boot, the native driver
model, or core OS services. A compatibility runner or package being present
does not mean an arbitrary upstream module works. Core devices need native OS
drivers and stable OS device interfaces; compatibility can extend coverage
without becoming a boot dependency.

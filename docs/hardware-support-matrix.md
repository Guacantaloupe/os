# Hardware Support Matrix

Status snapshot: 2026-12-05. This matrix describes what the current OS can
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
| IOMMU and DMA | x86 VT-d isolation has QEMU-path evidence with current topology limits. AArch64 SMMUv3 code is present but not validated as a general driver path. | `kernel/src/iommu/vtd.c`, `kernel/src/obj/device.c`. |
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

| Hardware | Current status | Evidence and limits |
|---|---|---|
| Firmware framebuffer | Working as a boot-provided linear framebuffer with software composition. No general modesetting or connector control. | `kernel/src/display/framebuffer.c`. |
| VirtIO-GPU | x86-64 2D present implementation exists; it is software-rendered and lacks 3D acceleration. Guest runtime acceptance is still pending. | `kernel/user/virtio_gpu_2d.c`, `kernel/include/abi/gpu_output.h`, `docs/graphics.md`. |
| Intel, AMD, NVIDIA GPUs | Not currently working as GPU drivers. Intel/NVIDIA PCI probes and Linux module packaging/isolated-runner plumbing exist; AMD has no integrated native GPU driver. No vendor GPU initialization, DRM/KMS display, command submission, or 3D acceleration is established. | `kernel/user/gpu_pci_probe.c`, `scripts/package-i915-linux-driver.py`, `scripts/package-nvidia-linux-driver.py`, `docs/gpu-upstream.md`. |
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

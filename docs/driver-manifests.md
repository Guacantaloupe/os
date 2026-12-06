# Driver Manifest Modules

The driver manager can load up to 16 external manifest modules at boot. Give each manifest module a
unique Limine module tag beginning with `manifest:driver:`. The manager checks
the module format and every requested resource, then starts the matching user
image. Adding a driver policy does not require editing kernel source.

## Binary format

The checked-in UART policy is the working example in
[`config/driver-uart.json`](../config/driver-uart.json). Build scripts compile
JSON policies into Limine modules with
[`make-driver-manifest.js`](../scripts/make-driver-manifest.js). Add the
generated module to the Limine configuration and include it in the boot image.
These policy changes do not require editing or relinking the kernel. The x86
build needs Node.js to compile JSON policies into binary modules.

[`config/driver-ahci-dma-test.json`](../config/driver-ahci-dma-test.json) shows
a unique AHCI class-code match, a DMA-enabled Device capability, a writable
two-page BAR mapping, and a two-page Memory Broker quota. The driver runs in
user mode, maps only those two approved pages for DMA, completes one read
command, then stops Bus Master and unmaps the buffers before exiting. Its QEMU
smoke also verifies that a second unmap of the released IOVA fails and the
revoked MemoryObject capability cannot establish a fresh DMA mapping. The
kernel does not run AHCI command code or access the controller BAR directly.
Unmapped-IOVA fault injection remains a separate diagnostic action because it
quarantines the controller for the rest of the boot.

Use the fixed-width structures in
[`kernel/src/drivers/manifest.h`](../kernel/src/drivers/manifest.h). The module
contains one `driver_manifest_wire_t`, immediately followed by exactly
`resource_count` `driver_manifest_resource_t` records. Set `header_size` to
`sizeof(driver_manifest_wire_t)` and `total_size` to the complete module size.
Use version 1 and the published magic value. Reserved fields must be zero.
Names and image tags must be nonempty and NUL-terminated in their fixed arrays.
Bytes after the first NUL must also be zero; the kernel rejects noncanonical
padding so each accepted string has one wire representation.
For IRQ resources, JSON `parent_resource` uses the normal zero-based index;
the generator encodes PCI parents as index plus one in the v1 wire field, while
wire value zero preserves the legacy unparented-IRQ representation.

The `image_module` field names a separate Limine module tag containing the
driver's flat user image. `entry` must point inside its mapping, which starts
at `0x400000`; the stack pointer is currently fixed at `0x80000000`.
When restart is disabled, `restart_irq` must be `UINT32_MAX` and the window
must be zero. When restart is enabled, the matching IRQ resource must be listed
and the policy must set a nonzero restart limit and time window.
Each IRQ line can appear in at most one accepted boot manifest because this
kernel's IRQ endpoint model assigns one owner per line. The supervisor restarts
the matching manifest by quarantined IRQ line, so it does not need a hardcoded
driver ID or IRQ number. A driver with an IRQ resource must bind it within five
seconds of being started; otherwise the kernel quarantines the line, terminates
the driver and reports the failure to the supervisor.
Each reachable PCI function can belong to only one PCI Device/Match resource
across accepted manifests; duplicate exact targets and match resources that
resolve to the same unique function are rejected before any driver starts.
On x86-64, accepted manifests also cannot expose overlapping physical MMIO
pages to different driver groups. The manager compares direct MMIO regions and
resolves BAR-relative MMIO children to physical ranges before granting either
driver; this catches aliased BAR assignments even when the PCI functions
differ. AArch64 platform manifests independently reject overlapping device
windows and overlapping MMIO child ranges during DTB resolution.

## Resource records

The generator and kernel both validate rights by resource type. In particular,
IRQ resources require `write`, endpoints require `read`, MMIO requires `read`,
and Memory Broker rights require `write` with optional `grant`; `grant` permits
the driver to transfer that same quota capability to child threads in its own
isolated group. The optional-IRQ placeholder is the exception: it requires
zero rights. The kernel rejects transfer to a different driver group even
when `grant` is present. It is absent by default and no other Memory Broker
rights are accepted. Invalid combinations fail before a driver is started. The
generator also rejects malformed resource arguments (including invalid PCI
addresses, parent indexes, MMIO ranges,
reserved bits, MMIO children whose earlier parent is not a read/write PCI
resource, child rights exceeding that parent, and memory quotas) and I/O
ranges wider than 256 ports. These
early checks improve policy authoring; it also rejects I/O ranges that overlap
known kernel control ports, including COM1. The kernel repeats the
security-critical checks when it parses a boot manifest, so a hand-crafted
module cannot rely on the generator's validation.

| Type | Fields | Limits |
|---|---|---|
| Private endpoint | `arg0 = endpoint ID`; `arg1 = role flags` | Creates a driver-private IPC endpoint. IDs range from 0 to 31 and each slot may be declared once per manifest. `arg1` bit 0 opts into orderly stop, bit 1 opts into application-group exit notification, and bit 2 (`DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT`) advertises the versioned GPU query/present service. GPU-output endpoints require read/write rights. The x86-64 compositor discovers up to four advertised providers through the driver manager, in manifest/resource order, and passes each a separate endpoint and frame broker capability. It selects one usable provider for presentation; it does not yet compose multiple displays. No usable provider leaves the firmware framebuffer path active. AArch64 validates the role and exposes manager enumeration/installation helpers, but its compositor handoff is not wired yet. Lifecycle opt-ins remain limited to slot 1. |
| Service endpoint | `arg0 = DRIVER_SERVICE_ECHO` | Connects to the existing echo service. |
| IRQ | `arg0 = line`; optional `parent_resource = earlier PCI index` | Requires write rights and explicit acknowledgements. PCI IRQs use an Interrupt Line below 16, must name a prior PCI resource, and the kernel verifies the function's Interrupt Pin and Interrupt Line. An unparented IRQ is accepted only for IRQ3 with a COM2 port range; COM1 is reserved for the kernel console. |
| Optional IRQ slot | no fields; `rights` must be empty | Reserves the handle index without installing a capability, stores `UINT32_MAX` for that resource in the manager's handle array, and preserves later manifest slots and capability handles for MSI/MSI-X-only devices. `arg0`, `arg1`, `arg2`, and `parent_resource` must all be zero, and no IRQ or MMIO resource may name this slot as its parent. |
| PCI device | `arg0 = bus`, `arg1 = device`, `arg2 = function` | Requires `read`; add `write` only for device control. Bus/device/function are range-checked. A PCI resource used as an IRQ or MMIO parent must also include `write`. Add `dma` only when this driver must map DMA buffers and enable Bus Master; DMA requires `write` and an isolated IOMMU domain. |
| PCI match | `arg0 = vendor ID`, `arg1 = device ID`, `arg2 = class code` | `65535` vendor/device and `4294967295` class are wildcards. Requires `read` and at least one exact selector; it may be read-only for safe identity probes. Add `write` only for PCI control, IRQ, or MMIO use. Only a unique match on a reachable segment-0 bus is authorized. Add `dma` only with `write` and an isolated IOMMU domain. |
| PCI subsystem match | `arg0 = vendor ID`, `arg1 = device ID`, plus exact `subsystem_vendor_id` and `subsystem_device_id` | Requires `read` and resolves only a unique type-0 function with all four IDs equal; `write` is optional for identity probes and required for device control. The generator packs subsystem vendor in the high 16 bits and subsystem device in the low 16 bits of the wire `arg2`. Useful for board-specific GPU drivers; `dma` requires `write` and an isolated IOMMU domain. |
| MMIO region | `parent_resource = earlier PCI device`, `arg0 = physical base`, `arg1 = pages` | Up to 4096 pages; the complete range must fit a memory BAR and reserved physical memory. Rights must be a subset of the parent Device capability. |
| MMIO BAR range | `parent_resource = earlier PCI device`, `arg0 = BAR slot`, `arg1 = offset pages`, `arg2 = pages` | Resolves the BAR address at boot; range must fit the BAR. At most 4096 pages per grant. Rights must be a subset of the parent Device capability. Linux `.ko` profiles may declare up to six independent grants; each grant is bound to a BAR slot and explicit BAR-relative page offset. A mapping must fit exactly one grant, and a full-BAR `pci_iomap` requires one grant covering the whole BAR. Resource claiming is separate from mapping authority. Duplicate/overlapping grants and aliased capability handles fail closed. |
| Memory Broker | `arg0 = page quota` (0 selects the 1024-page default) | Requires `write`; optionally add `grant` to delegate the same quota to child threads within the driver group. Quota is at most 32768 pages and remains charged while any allocated MemoryObject is alive. Each MemoryObject is at most 16384 pages (64 MiB); a larger guest mapping can use adjacent objects. The system-wide MemoryObject budget is 32768 pages. The manager retains the per-manifest quota across restarts, so exported objects remain charged to the same limit. |
| Firmware blob | `firmware_id` and exact `size_bytes` in the JSON manifest | Requires exactly `read`; IDs must be unique across all accepted boot manifests and each blob is limited to 64 MiB. The boot module tag must be `firmware:<8 lowercase hex ID>:<64 lowercase SHA-256 hex digits>`. The manager rejects cross-manifest ID reuse before firmware validation/cache lookup, then checks the exact size and digest, copies the bytes into a new zero-padded MemoryObject, and gives the driver only a read capability. The driver cannot enumerate or read other boot modules through this capability. |

Create the firmware module tag from a payload with
`python scripts/firmware_module_tag.py 1 path/to/firmware.bin`. Use its tag as
the Limine `module_string`, and put the returned byte count in a manifest
resource such as:

```json
{"type":"firmware_blob","rights":["read"],"firmware_id":1,"size_bytes":123456}
```

GPU Linux compatibility manifests can provide the original `.ko` as a separate
read-only boot artifact rather than embedding it in the runner ELF:

```json
{"type":"driver_module_image","rights":["read"],"module_id":23,"size":25165824,"sha256":"<64 lowercase hex digits>","file":"driver-module-00000017-<sha256>.ko"}
```

`module_id` must be a nonzero 32-bit value equal to the manifest's driver ID;
`size` is limited to 64 MiB; and `sha256` and `file` must agree with the
Limine tag `driver-module:<8 lowercase hex digits>:<sha256>`. The image builder
checks the staged file size and digest, validates global ID uniqueness, and
requires each active resource to match exactly one boot module path/tag pair.
The runner receives the read-only module-image capability in resource slot 5;
for the GPU profile, firmware resource handles start at slot 6.

The SHA-256 tag detects a mismatched boot payload; it does not authenticate a
boot configuration by itself. Firmware authenticity still depends on the
trusted boot chain and, for release images, Secure Boot policy.

The GPU packagers reserve `0x49xxxxxx` for i915 firmware IDs and
`0x4exxxxxx` for NVIDIA firmware IDs. The x86-64 image builder validates these
ranges and rejects any reused firmware ID across the built-in module list and
both vendor staging bundles. It also resolves every active `manifest:driver:`
tag to its checked-in config or staged descriptor and rejects duplicate
driver-manifest IDs, duplicate active firmware references, or references
without a matching boot module.
Other drivers must also allocate IDs globally; the kernel driver manager
repeats the firmware cross-manifest check for every ISA.

The Linux `.ko` Ring 3 runner can expose selected firmware through repeated
`--firmware-map NAME=HANDLE:SIZE` package options. Each entry must name a
`firmware_blob` capability declared in that driver's manifest, using the
capability handle installed in the runner and the exact manifest byte size.
Names are exact normalized relative paths (for example,
`i915/skl_dmc_ver1_27.bin`); there is no host filesystem lookup or fallback.
The package profile permits at most 16 names and 64 MiB total firmware per
runner. Firmware mappings also require a writable Memory Broker capability
to allocate external DBT guest memory. Pass it with
`--guest-memory-broker-cap-handle`; the package may reuse the configured DMA
or native-DBT broker. Its quota must cover the runner's guest memory plus the
driver's other allocations. A profile using the full firmware allowance needs
at least 66 MiB of guest heap plus separate source mappings before other guest
allocations; the runner's page-footprint estimator rejects profiles whose
aggregate exceeds the 32768-page system budget. Large contiguous firmware
MemoryObjects can fail allocation when physical RAM is fragmented. Synchronous
`request_firmware`, `firmware_request_nowarn`, `request_firmware_direct`,
`devm_request_firmware`, and `release_firmware` are supported for these explicit
mappings. `request_firmware_nowait` and other unimplemented firmware APIs
remain unavailable and cause module import resolution to fail closed.
The original capability is mapped read-only; requested bytes are copied into
the driver's private bounded DBT heap, which resides in broker-allocated
external guest memory so large firmware blobs do not inflate the runner ELF.
The guest receives read-only direct-map aliases, never host pointers or
firmware belonging to another driver.

For example, if the manifest installs firmware capability handle 3 with a
payload size of 123456 bytes:

```text
--guest-memory-broker-cap-handle 4 --firmware-map i915/skl_dmc_ver1_27.bin=3:123456
```

A PCI Device resource without `dma` may authorize control, BAR, or PIO access on
systems without VT-d, but the kernel clears and never grants Bus Master for
that capability. Requesting `dma` requires a successfully attached VT-d domain;
without one the manifest is rejected.

An x86-64 or AArch64 driver may call `SYS_DEVICE_INFO(device_cap, buffer,
capacity)` on a read-capable PCI Device capability to retrieve the
vendor/device and subsystem IDs, class code, revision, BDF, and six standard
BAR descriptors (base, size, I/O versus memory, prefetchable, and 64-bit
flags). The kernel probes and caches BAR metadata before the driver starts,
with I/O and memory decode disabled, and restores the original BAR and command
values; the query itself never probes or changes PCI configuration space. A
zero buffer address returns the full current structure size; a nonzero buffer
copies at most its capacity, reports the copied prefix size in `size`, and
returns the copied byte count. This keeps older 168-byte callers working while
the ABI 1.34 tail adds the subsystem IDs. The kernel revalidates the cached
subsystem identity along with the rest of the PCI function before returning
the data, so a hotplug replacement with different board IDs loses the old
capability. The metadata does not grant mapping rights: a driver still needs a
manifest-authorized MMIO capability for each range. Device discovery and
authorization remain the trusted manager's job. The
`KERNEL_ABI_FEATURE_PCI_DEVICE_INFO` and
`KERNEL_ABI_FEATURE_PCI_DEVICE_SUBSYSTEM_IDS` bits advertise the interface and
the appended IDs.

The Linux `.ko` runner accepts at most six independent MMIO BAR grants per
runner. Each grant binds an explicit capability handle, BAR slot, BAR-relative
page offset, page-aligned absolute physical base, and page count. Multiple
disjoint subranges of the same BAR may use distinct capability handles, but
duplicate or overlapping BAR-relative ranges, repeated handles, physical
overlaps, overflow, and cross-grant requests fail closed. Every `ioremap` and
`pci_iomap_range` request must fall wholly inside exactly one grant and, for a
BAR-backed request, inside that exact BAR. A full-BAR `pci_iomap` succeeds only
when one grant covers the entire BAR; it is never silently truncated to a
granted subrange. `pci_request_region(s)` only models Linux resource claiming
and does not grant mapping authority, so it may claim an exact device memory BAR
whose MMIO grant covers only a subrange. The legacy single
`--mmio-cap-handle`/`--mmio-physical-base`/`--mmio-pages` profile and offset-zero
BAR forms remain supported. Repeated `--mmio-grant` entries accept
`HANDLE:BASE:PAGES`, `HANDLE:BAR_INDEX:BASE:PAGES`, or
`HANDLE:BAR_INDEX:OFFSET_PAGES:BASE:PAGES`. This represents separate BAR0/BAR1
windows and bounded subranges for NVIDIA and multi-BAR Intel devices, but it is
plumbing only: it does not initialize a GPU, boot firmware, submit commands, or
constitute Intel/NVIDIA hardware support.

## AArch64 platform manifests

The AArch64 manager accepts the same v1 wire format with an architecture-specific
resource subset. Generate it with:

```sh
node scripts/make-driver-manifest.js --arch aarch64 config.json \
  esp_aarch64/driver-example.manifest
```

Add the driver image and manifest as Limine modules in
`bootloader/limine-aarch64.conf`. Set the manifest module tag to
`manifest:driver:<name>` and make its `image_module` match the driver's module
tag. The AArch64 build hashes every configured module path before assembling
the image.

Each platform device resource uses `type: "platform_device"` and read/write
rights. It may identify an active root-bus DTB node by its unique phandle in
`arg0`, or use the `compatible` field with `arm,pl011` or `arm,pl031` to select
the unique active node with that compatible string. The compatible selector
is encoded as `arg0: 0` and a kernel-defined ID in `arg1`; it avoids
hard-coding firmware-assigned phandles in portable policies. The kernel
resolves either selector itself and requires one page-aligned reserved
MMIO region plus one level-high GICv2 SPI. Before granting raw MMIO, the
kernel also requires the DTB compatible list to include an audited
non-bus-master peripheral (`arm,pl011` UART or `arm,pl031` RTC) and rejects
nodes declaring DMA/IOMMU links or DMA memory regions (`dmas`, `iommus`,
`dma-ranges`, `memory-region`, and related properties). All other device types
are rejected until AArch64 has an enabled IOMMU/SMMU DMA isolation path. Each
device must
have exactly one IRQ child and at least one MMIO region child. An IRQ's JSON
`parent_resource` is the zero-based index of its earlier platform device;
`arg0` may be zero to bind the SPI resolved from that parent device, or may
specify the exact SPI ID. MMIO `arg0: 0` and `arg1: 0` request the complete
DTB-described device window; otherwise, `arg0` is a physical base and `arg1`
is a page count wholly contained in that window. The
manager rejects the kernel UART, GIC windows, duplicate devices/IRQs, and
overlapping resources before it starts any driver.

A software-only AArch64 compatibility guest may use a manifest with exactly
one Memory Broker resource and no device, IRQ, endpoint, or snapshot resources.
This launches an isolated user process without hardware authority.

AArch64 currently rejects PCI, port I/O, DMA resources, and platform devices
outside the `arm,pl011` / `arm,pl031` allowlist. The common capability layer
also rejects every AArch64 `CAP_DMA`, the DMA map/unmap and Bus Master syscalls
fail closed, and AArch64 does not advertise the DMA IOVA ABI features. These
gates remain in force even when the SMMU global-abort probe succeeds; DMA
authority must not be added until per-device domains and fault handling are
implemented and validated. The kernel now has bounded Stage-2 page-table and
per-StreamID STE management primitives, but keeps SMMUEN clear; PCI bus-master
revocation, domain-to-device capability wiring, targeted fault recovery, and
runtime SMMU validation are still missing. This matters because granting MMIO to a
bus-master-capable peripheral would let its hardware access physical memory
without a `CAP_DMA` capability. Its only shared service resource is the
built-in Echo endpoint (`DRIVER_SERVICE_ECHO`).
It may grant one per-driver Memory Broker with a quota of at most 32768 pages
(`arg0: 0` selects the 1024-page default);
the global MemoryObject page limit applies as well. A manifest may opt into at most three restart attempts in any
continuous 6000-tick window. The supervisor restarts only after the failed thread
group is fully quiesced; once the limit is exhausted, the IRQ remains
quarantined. The checked-in AArch64 boot configuration includes
[`config/driver-pl031-aarch64.json`](../config/driver-pl031-aarch64.json), a
user-mode PL031 alarm driver built into the image with its manifest. The
manifest uses compatible selection and DTB-resolved IRQ/MMIO values. AArch64 QEMU runtime now confirms the manifest is accepted, the isolated user driver starts, maps the authorized RTC window, receives the PL031 alarm IRQ once per second, clears/rearms it, and acknowledges each interrupt. This validates the non-DMA PL031 MMIO/IRQ path on QEMU virt; it does not validate SMMU/IOMMU DMA isolation, other device classes, or physical hardware.

The manifest-level `io_port_base` / `io_port_count` pair authorizes a contiguous
port range through the per-CPU TSS I/O bitmap. The range is limited to 256
ports, must avoid protected legacy control ports and ACPI FADT-declared
System I/O registers (SMI, power management, reset, and sleep controls), and must fit either the
legacy serial policy or an I/O BAR on a Device capability in the same manifest.
This bound also limits the work needed to update the bitmap during a context
switch.

DMA mapping names an IOVA, a MemoryObject page offset, a page count, and device
read/write permissions. The kernel rejects ranges outside the MemoryObject, so
the device sees only the pages requested, not the whole object. If mapping is
requested while Bus Master is active, the kernel temporarily stops it. VT-d
cache invalidation and DMA drain finish before the kernel attempts to restore
Bus Master; if that transition fails, the device remains stopped and can be
enabled again through `SYS_DEVICE_BUS_MASTER`.
After mapping approved DMA buffers, a driver can request PCI bus mastering
with `SYS_DEVICE_BUS_MASTER` using its Device capability with both `write` and
`dma` rights. Enabling
also requires at least one approved DMA mapping and an active VT-d context for
that same requester. `CAP_WRITE` alone permits device control but cannot map
DMA or enable Bus Master. DMA unmap disables bus mastering before changing the
domain mappings. Revoking `dma` stops Bus Master, removes all DMA mappings and
releases their pinned pages; if cleanup cannot be confirmed, the domain is
detached and the device is quarantined.
The manager gives Device and MMIO capabilities an internal `CAP_GRANT` right
so a driver can explicitly delegate them to workers in its own thread group.
The right is not requestable in an external manifest. Capability transfer and
hardware entry points both check the owning driver group, so this delegation
does not let the driver pass device authority to another driver or process.
External manifests cannot grant `CAP_GRANT` to service endpoints; the manifest
generator rejects such policies before producing a module. The driver that
owns a hardware function remains identifiable so a DMA fault can terminate
its thread group and revoke all of its hardware capabilities.

An IRQ resource with a Device parent is installed as a child of that Device
capability in the revocation tree. Revoking the Device's write authority then
also revokes the IRQ, unbinds its endpoint, and quarantines the line. The
COM2-only legacy IRQ exception remains independent because it has no Device
parent.

An I/O port range is declared in the manifest header. The legacy serial
exception permits COM2 only; COM1 belongs to the kernel console. Other ranges
must fit within an I/O BAR belonging to a PCI Device resource in the same
manifest. PIC, PIT, DMA, RTC, keyboard-controller, and PCI config ports are
always rejected. If no valid FADT is available, only COM2 may be delegated.
At boot, the manager rejects manifests
whose declared port ranges overlap an already accepted manifest, so two
independent drivers cannot receive I/O authority over the same ports. Drivers
start only after the resource records and I/O range pass validation.

## Trust boundary

These manifests are boot policy supplied by the system image. The kernel
validates bounds and hardware ownership, but does not authenticate the module
cryptographically. Build scripts now append BLAKE2b-512 digests to every
kernel and module path in the generated Limine configuration and immediately
check them against the copied image files; paths resolving outside the image
root, including through symlinks, are rejected. `scripts/verify-limine-config.js`
repeats that check on a built image before packaging. Limine documents
that, on UEFI Secure Boot, it enforces those hashes only when the config digest
has also been enrolled into a signed Limine EFI executable. The repository's
checked-in EFI executables remain unsigned for development. For release images,
`scripts/package-secure-release.ps1` is the packaging entry point: it copies a
built image to a new output directory, verifies every configured module digest,
enrolls the generated config digest into the Limine EFI copy, signs it with
caller-supplied key/certificate files, verifies the PE signature, and checks
the signed image itself for exactly one `++CONFIG_B2SUM_SIGNATURE++` marker
followed by the expected 128-character BLAKE2b-512 digest of `limine.conf`.
Missing, duplicate, reset-to-zero, malformed, or mismatched enrollment aborts
packaging. The output directory is published only after all checks pass. It
fails closed when tools,
keys, certificates, hashes, or signature verification are missing or invalid.
The script does not create, store, or enroll private keys. The certificate must
already be trusted by the machine firmware, and UEFI Secure Boot must be
enabled. A manifest grants access only to the resources it names; DMA remains
constrained by a per-device VT-d domain and approved MemoryObjects. After
building the x86 image, pass the Limine host tool, `sbsign`, `sbverify`, your
existing private key and certificate, and a new output directory:

```sh
pwsh -File scripts/package-secure-release.ps1 -Architecture x86_64 \
  -LimineTool /path/to/limine -Sbsign /path/to/sbsign \
  -Sbverify /path/to/sbverify -PrivateKey /secure/keys/db.key \
  -Certificate /secure/keys/db.crt -OutputDirectory /output/os-x86_64
```

For AArch64, package the `esp_aarch64` image with a certificate trusted by its
firmware:

```sh
pwsh -File scripts/package-secure-release.ps1 -Architecture aarch64 \
  -LimineTool /path/to/limine -Sbsign /path/to/sbsign \
  -Sbverify /path/to/sbverify -PrivateKey /secure/keys/db.key \
  -Certificate /secure/keys/db.crt -OutputDirectory /output/os-aarch64
```

The output directory contains a complete image copy with the signed Limine EFI
at the architecture's normal firmware boot path. The calling system must still
enroll the certificate in UEFI `db` before enabling Secure Boot.

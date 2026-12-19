# Native NVIDIA Ada GSP boot preparation and DMA staging

`kernel/user/nvidia_gsp_dma_stage.c` is an opt-in native x86-64 Ring 3 service
for the detected RTX 4060 Laptop profile (`10de:28a0`, AD107/Ada). It reads the
paired GSP and UCODES firmware objects and the three validated AD102
`bootloader`, `booter_load`, and `booter_unload` assets. It copies the GSP ELF
sections and boot assets into page-aligned broker-backed MemoryObjects, maps
the immutable UCODES source object directly for device reads, and tears down
all mappings. The service itself does not use Linux `.ko`, map or write GPU
registers or MMIO, enable PCI Bus Master, execute any firmware, boot GSP, submit
a GPU command, or provide display/3D output.

The only hardware observation is one kernel-mediated read of the pinned SEC2
ucode fuse dword for the exact `10de:28a0` device, reached through
`SYS_DEVICE_SEC2_UCODE_FUSE_VERSION` (83, ABI 1.42). The service issues that
query only after it has created and sealed a live read-only DMA lease for its
`.fwimage` and signature staging buffers, because the kernel requires that
existing exact-device lease. After the accessor's exact BAR0/MSI-X and Bus
Master checks, the kernel may set only Memory Space Enable if it is clear; the
service still holds no PCI write right. The kernel returns only NVIDIA's
derived ucode version, never the raw fuse value. That version selects a booter
signature; it is a source-derived device observation, not signature
authentication.

The service can now build the exact AD107 first-boot WPR metadata from the
kernel's decoded FB/VGA/MMU observation and the release-pinned asset profile.
It computes and stages the metadata as a separate read-only DMA object. This
is still a CPU-only layout result: framebuffer placement, GPU ownership, reset,
SEC2 MMIO authorization, Bus Master Enable, and firmware execution remain
closed.

## Capability and buffer layout

The manifest fixes capability handles by resource order:

| Handle | Resource |
|---|---|
| 0 | Exact PCI display-device match with DMA authority |
| 1 | Read-only GSP `firmware_blob` |
| 2 | Paired read-only UCODES `firmware_blob` |
| 3 | Read-only AD102 `bootloader` `firmware_blob` |
| 4 | Read-only AD102 `booter_load` `firmware_blob` |
| 5 | Read-only AD102 `booter_unload` `firmware_blob` |
| 6 | Memory Broker whose quota covers the six copied output MemoryObjects |

There are five firmware asset groups and six broker-backed output MemoryObjects:
five page-aligned payload copies because `.fwimage` and `.fwsignature_ad10x` are
separate buffers, plus the Radix3 page table. The payload copies are `.fwimage`,
`.fwsignature_ad10x`, the raw embedded bootloader image, and the complete
`booter_load` and `booter_unload` assets. UCODES uses its verified immutable
firmware MemoryObject directly and does not allocate a duplicate copy. Each
firmware resource declares the exact
byte size validated by the builder, and its Limine module tag binds the exact
lowercase SHA-256. The kernel verifies each ID, size,
and digest before installing a read-only firmware MemoryObject.

The service queries `SYS_FIRMWARE_BLOB_INFO` (78) for slots 1 through 5 and
compares every ID, exact byte size, and SHA-256 against the compiled profile.
It also requires the declared GSP release, UCODES release, and shared AD102 boot
asset release strings to match. No source is mapped and no DMA buffer is
allocated unless all five capabilities and all release assertions pass. The
service then validates the Device identity, all five source page counts, and
the GSP ELF; it requires one uncompressed `.fwimage`, one
`.fwsignature_ad10x`, and one `.fwversion` matching the GSP release.

The PCI capability grants `CAP_READ|CAP_DMA` and deliberately omits `CAP_WRITE`.
That is sufficient for PCI config reads and device-read DMA mappings, while the
kernel's Bus Master control requires write authority. The kernel clears Bus
Master before issuing the capability. If the service later observes it set, it
fails closed instead of trying to change hardware state; capability teardown
remains kernel-owned. The payload mappings use `DMA_DEVICE_READ` only. A future
sysmem metadata payload would additionally need the verified Booter IOVA
handoff and read-only Device DMA authority; this stage creates no such object
or manifest.

### Kernel-mediated SEC2 ucode fuse version

The fuse accessor is deliberately narrower than a general MMIO read. It accepts
one `Device` capability, one 1-based `ucode_id` in `1..16`, and a writable
32-bit output pointer. The kernel checks all of the following before observing
anything:

- the capability is the caller-owned exact `10de:28a0` PCI function with class
  `030000`, `CAP_READ|CAP_DMA`, and a live isolated IOMMU domain;
- at least one live `DMA_DEVICE_READ` mapping names a MemoryObject that is
  `writes_sealed` and whose `dma_owner_group_id` equals the Device owner;
- Bus Master is off. After the exact BAR0/MSI-X bounds checks, if Memory Space
  Enable is clear the kernel may set only that bit through its checked decode
  helper, then re-read PCI Command and require MSE on and Bus Master off;
- BAR0 is an assigned memory BAR that contains the aligned selected dword,
  with checked overflow and MSI-X-table overlap rejection matching the existing
  safe MMIO read path.

It then performs exactly one kernel-only dword read at
`0x00824140 + 4 * (ucode_id - 1)`, rechecks the PCI Command register and full
PCI identity, and publishes only the derived version. A zero raw value stays
version 0; a nonzero raw value becomes
`HIGHESTBITIDX_32(raw) + 1`. The service cannot name a BAR, register, or raw
offset, cannot request `CAP_WRITE`, and receives no PCI-write or MMIO API. Only
the kernel may set MSE inside this exact accessor; it never enables Bus Master
and exposes no reset, SEC2 command, or firmware execution path.

The source is the pinned NVIDIA/open-gpu-kernel-modules 620.85.02 commit
`f6913565e860631c94879f463d0f3e0a7e7da9e2`:
`kernel_sec2_ga100.c` restricts the index to 16 and reads the dword above, while
the GA100 `dev_fuse.h` defines `NV_FUSE_OPT_FPF_SEC2_UCODE1_VERSION` as
`0x00824140`. The booter container's embedded `fuse_version` and the profile's
cached metadata remain structural parse checks; neither is used as the device
fuse value for signature selection.

The service order matters: it parses and validates the profile, firmware ELF,
bootloader, and booter descriptors first; computes the page budgets; then maps,
seals, and synchronizes the `.fwimage` and `.fwsignature_ad10x` read-only DMA
leases while Bus Master stays off. Only after those live leases exist does it
query the fuse and build the signature-patch descriptors. It then allocates the
CPU-writable booter staging copies, applies the selected signature while the
copies are still writable, removes CPU write permission, seals the objects, and
maps them read-only for the device. This remains CPU plan/staging work: the
kernel gate is not weakened, no SEC2 MMIO or reset authority is added, and no
booter or GSP firmware is executed.

Firmware metadata follows the MemoryObject through a valid capability move and
is released with the object. Firmware caps are installed read-only without
`CAP_GRANT`, so they cannot be passed onward through the normal
capability-transfer syscall. Revoking the cap or stopping/tearing down its
driver thread follows the normal MemoryObject reference lifecycle; the metadata
is freed with the last reference and does not survive a restart as stale
authority. Existing Linux `execve` replacement keeps the thread's capability
table, so if a thread already has these firmware caps, the same authority and
bound metadata remain available after exec; this is the kernel's existing
capability lifecycle, not metadata recreated from the new image.

## Staging flow

After the identity checks, the service maps the GSP source read-only and
validates its ELF. It maps the UCODES and three boot-asset sources read-only,
then parses the AD102 bootloader container and its 84-byte
`RM_RISCV_UCODE_DESC`. It bounds all six described image sections, checks the
documented 256-byte alignment for manifest and monitor code/data, and rejects
overlapping sections. The service allocates six zeroed broker-backed
MemoryObjects. It copies only the validated `.fwimage` and
`.fwsignature_ad10x` ranges, the raw bootloader image without its
container/descriptor, and the complete booter load/unload assets. It maps the
already hash-verified UCODES firmware MemoryObject itself as read-only DMA.
Before allocating the booter copies, it computes the page budgets, creates and
seals the `.fwimage` and `.fwsignature_ad10x` read-only DMA leases, queries the
fuse through that live lease, and builds the signature-patch descriptors. Only
then does it allocate the CPU-writable booter staging copies and apply the
selected signature before their write seal.

The C service does not parse UCODES. The AD102 asset layouts are validated
offline by the upstream-grounded `validate_ada_boot_asset_directory` path; at
runtime it independently parses both the raw bootloader descriptor and the
`booter_load`/`booter_unload` `nvfw_bin_hdr`, `nvfw_hs_header_v2`, signatures,
patch metadata, and variable load descriptor. It bounds every range and rejects
overlapping code/data ranges before allocating DMA outputs. This structural
parse follows the fields consumed by Nouveau's `ga102_gsp_booter_ctor()`; it
does not authenticate signatures or execute either booter image. The only fuse
observation is the kernel-mediated accessor above, which returns a derived
version rather than raw register state. The bootloader parse is also needed because WPR metadata points
to the raw payload and uses descriptor offsets relative to that payload. After copying, the service
drops CPU write permission before installing each DMA lease. The five firmware
payload copies retain a read-only CPU mapping and enter the exact requester's
IOMMU domain with `DMA_DEVICE_READ` only. It then builds the Radix3 table after
all IOVAs are known, removes its CPU writable mapping, restores it read-only,
and maps it device-read-only. For the direct UCODES mapping, the service
removes the CPU alias first, creates a device-read lease on the immutable
firmware object, and leaves the CPU alias unmapped. The two GSP payloads, three
AD102 payloads, direct UCODES mapping, and Radix3 table make seven IOMMU
mappings. Each mapping is synchronized with `SYS_DMA_SYNC` in chunks no larger
than the kernel's 1 MiB syscall limit. After each broker payload's writable
CPU alias is removed and a read-only alias is restored, the service calls
`driver_dma_buffer_seal_writes` before the final DMA sync. The kernel accepts
the seal only for a broker-backed object with an active DMA lease owned by the
calling group and no writable mapping; it then permanently rejects CPU write
maps and device-write DMA maps through every capability, including independent
capabilities. It preserves the existing capability rights, read-only CPU
aliases, and device-read DMA lease, so the buffer can still be explicitly
unmapped during teardown. Sealing before the final sync prevents another
capability from changing the payload at or after the final sync point.
This stage never enables Bus Master or submits GPU commands, so those objects
are not exposed to active GPU execution. The service computes the required Nouveau
Radix3 page-table extent from `.fwimage` size using the documented three-level,
4-KiB / 512-entry layout, then builds the table after the table and image IOVAs
are known. The resulting table is a broker-backed, read-only DMA object.

The `.fwimage` DMA copy starts at byte zero of its own page-aligned object; the
ELF container's section offset is used only as the CPU source offset. Therefore
an unaligned source address such as `source_iova + section_offset` must not be
used as a Radix3 leaf PTE. The CPU builder rejects any unaligned table or image
IOVA. For NVIDIA release 620.85.02, the validated `.fwimage` ELF section starts
at file offset 64, so direct source mapping would need a separately verified
page-view design before it could replace the current aligned image copy.

Teardown revokes the six broker-backed DMA buffers, unmaps the direct UCODES IOMMU
lease without revoking its firmware capability, and then unmaps all five
firmware CPU sources. It preserves each live buffer or mapping's retained state
if a teardown step fails. Device capability installation clears inherited Bus
Master; the service re-reads the PCI Command register before and after mapping,
sync, and teardown. If it observes Bus Master unexpectedly on, it asks the
kernel to disable it, reports the anomaly, and does not report successful
cleanup.

## Page and quota bounds

The current x86 requester-domain ABI allows up to 32768 mapped pages (128 MiB)
in total for either supported IOMMU backend, VT-d or AMD-Vi. The profile checks
the combined GSP, direct UCODES, and boot-asset mappings against that bound.
The kernel's separate per-device cleanup limit is 4096 mapping records. The
system MemoryObject limit remains 32768 pages: source firmware objects plus
broker-backed copies are counted, while direct UCODES mapping adds no duplicate
object pages.

The builder also verifies that all five source objects plus the profile's six
broker-backed output page allowances remain within the existing 32768-page
global object budget. The broker quota uses the profile's conservative upper
bound: `.fwimage`, signature, full bootloader container size, and two booter
files. At runtime the bootloader output is only the smaller raw image payload,
and the actual broker usage stays below that bound. UCODES is included in the
device-domain DMA page total but excluded from broker pages because its
immutable source MemoryObject is mapped directly.
Systems without a verified x86 IOMMU isolation domain reject the manifest
before the service starts.

## Build

Without vendor firmware, this produces a compile-only service whose all-zero
profile exits immediately with failure. It generates no manifest or Limine
snippet:

```powershell
.\scripts\build-nvidia-gsp-dma-stage.ps1 -CompileOnly
```

A runtime artifact requires the GSP image, the matching UCODES image, and the
matching validated AD102 boot asset directory. First extract the upstream
startup assets with NVIDIA's published Nouveau extractor against a matching
`open-gpu-kernel-modules` source checkout:

```powershell
python path\to\open-gpu-kernel-modules\nouveau\extract-firmware-nouveau.py `
  -i path\to\open-gpu-kernel-modules `
  -o build\nvidia-nouveau-extracted `
  -r 620.85.02
```

Then build with all five firmware inputs and their explicit, equal releases:

```powershell
.\scripts\build-nvidia-gsp-dma-stage.ps1 `
  -FirmwarePath path\to\nvidia\620.85.02\gsp_ga10x.bin `
  -Release 620.85.02 `
  -UcodesPath path\to\nvidia\620.85.02\ucodes_ga10x.bin `
  -UcodesRelease 620.85.02 `
  -AdaBootAssetsDirectory build\nvidia-nouveau-extracted\nvidia\ad102\gsp `
  -AdaBootAssetsRelease 620.85.02 `
  -ManifestId 25 `
  -FirmwareId 0x4e00f001 `
  -UcodesFirmwareId 0x4e00f002 `
  -BootloaderFirmwareId 0x4e00f003 `
  -BooterLoadFirmwareId 0x4e00f004 `
  -BooterUnloadFirmwareId 0x4e00f005
```

The builder structurally validates the staged GSP ELF, requires the three
release strings to be equal, and validates the exact release-named
`bootloader-<release>.bin`, `booter_load-<release>.bin`, and
`booter_unload-<release>.bin` files from the official extractor's
`nvidia/ad102/gsp` output directory. NVIDIA's extractor maps `ad107` to `ad102`,
so this profile labels target PCI `10de:28a0` / AD107 separately from the
upstream asset family. The validator checks each bounded `nvfw_bin_hdr`, GSP
boot descriptor, booter header, signature array, patch metadata, variable booter
descriptor, embedded section ranges, non-overlap, and documented alignment
before generating the profile. It hashes each complete file and the parsed
descriptor, signature, image, and booter code/data ranges.

The builder derives each boot asset's exact `file_size_bytes` and SHA-256 from
`validate_ada_boot_asset_directory`, cross-checks the staged bytes against those
values, and then embeds each ID, size, digest, and the shared release assertion
in the compiled profile and manifest. The three files are copied under
`nvidia/ad102/gsp` and are firmware capabilities, Limine modules, and service
inputs; the bootloader payload is copied into a broker output object after its
container is parsed. The generated snippet uses module paths such as
`boot():/nvidia/ad102/gsp/bootloader-<release>.bin`. The booter load/unload
layouts remain parser-validated offline; the Ring 3 service treats them as
opaque bytes.

`staging.json` records the validated GSP sections, the full AD102 validator
metadata, each boot-asset firmware ID, file, size, SHA-256, and profile output
page allowance, all source and output page counts, the IOMMU total, the
separate broker quota, and the 32768-page domain/global budgets. It also records
the pinned SEC2 fuse source, register base/stride, 1..16 ucode range, exact
conversion, the ABI accessor name, that the query runs only after a sealed
read-only lease exists, that the kernel may set only MSE inside the accessor
after its exact BAR0/MSI-X and Bus Master checks, and that no raw MMIO or
PCI-write API is exposed and the fuse read is not
signature authentication. It records that GSP was not booted and
that the boot assets were not executed. It records the PCI capability rights as
`read,dma`, no Bus Master enable authority, no caller PCI-write authority, no
MMIO authority, and the fail-closed policy for an unexpectedly set Bus Master
bit.

The builder writes a seven-resource manifest (PCI Device, five firmware blobs,
and one Memory Broker), both GSP/UCODES files, the three boot assets,
`staging.json`, and `limine-snippet.txt` under
`build/nvidia-gsp-dma-stage-x86_64-v14`. UCODES has no independent release
parser in this path: its source release is the caller's assertion, and the
digest binds the exact bytes without authenticating the publisher or proving
that assertion. The AD102 asset release has the same caller-assertion basis
because those extracted binaries do not embed an NVIDIA release ID.

The builder refuses to overwrite an existing output directory and refuses a
runtime build without `-AdaBootAssetsDirectory`/`-AdaBootAssetsRelease`. The
manifest ID must be unused. All five firmware IDs must be distinct and globally
unique in the reserved NVIDIA range `0x4e000000..0x4effffff`. The normal image
builder checks active manifest and firmware ID collisions after the generated
artifacts are added to a boot config. This opt-in artifact is not added to
`scripts/build-x86_64.ps1` automatically.

## Current boundary

The NVIDIA-specific CPU helpers in `kernel/user/nvidia_gsp_boot_prepare.h`
construct a Nouveau Radix3 table from explicit IOVAs and serialize the public
256-byte `GspFwWprMetaV1` structure. The WPR constructor checks the supplied
framebuffer ranges, heaps, firmware and boot-image extents, VGA workspace,
IOVA alignment, and bootloader section ranges. It requires the WPR boot-image
span to match the serialized bootloader size, permits the upstream 256-byte
signature alignment, accepts only an explicitly supplied zero VF partition
count, and rejects unknown WPR flags or paging-config bits. It also has a pure CPU `snapshot -> layout ->
WPR V1` path. The versioned snapshot requires explicit presence bits for the
usable framebuffer size, the final VGA workspace offset, completed MMU-lock
query, FRTS size, effective WPR-end margin, non-WPR heap components, and the
WPR-heap result, RM boot-mode values, and completed CrashCat queue state. The
service now supplies FRTS, initial non-resume boot mode, and absent CrashCat
queue state from source-backed facts; these no longer require runtime provider
inputs.
Unknown or incomplete snapshots fail closed. It derives
`wprEnd`, FRTS, boot-bin, GSP image, WPR start/heap, and non-WPR heap offsets
with checked arithmetic, verifies that the source heap query used the exact
pre/post reservation sizes computed by the calculator, and then reuses the
existing WPR validator and serializer.

Kernel ABI 1.43 now exposes the three hardware inputs used by the AD107 WPR
layout path through an exact-device read-only query. It returns usable FB bytes
from the firmware-published `NV_USABLE_FB_SIZE_IN_MB`, the effective VGA
workspace offset after the upstream display-fuse and fallback rules, and the
AD107 MMU-lock HAL result. The pinned AD107 HAL reports the MMU-lock query
complete with no valid range and does not read the GA100 lock registers. The
kernel checks the exact `10de:28a0` function, sealed read-only DMA lease, BAR0
and MSI-X bounds, identity, and Bus Master state; it may set PCI MSE only and
returns decoded values rather than raw MMIO. The service binds these values
into its computed WPR snapshot and does not accept guessed framebuffer values.

The pinned AD107 source provides fixed ChipHal defaults: the GSP non-WPR
portion is 1 MiB, PMU non-WPR surface and misc reservations are zero, the top
pre-scrubbed FB size is 256 MiB, and scrubber ucode is supported. The build
profile records these values, plus the heap inputs, only for NVIDIA open
module release 620.85.02 after the GSP, UCODES, bootloader, and booter assets
pass their release-bound IDs, sizes, structure checks, and SHA-256 checks.
These are source-derived profile constants, not kernel-authenticated runtime
facts. Their non-WPR heap calculation follows NVIDIA's 64-KiB
`GSP_CARVEOUT_NONWPR_ALIGNMENT` and then the 1-MiB alignment in
`kgspPopulateWprMeta_TU102`.

The full no-override bare-metal heap request is deterministic for the initial
AD107 boot. NVIDIA's formula is `OS carveout + base + align_up(96 KiB *
ceil(usable FB / GiB), 1 MiB) + align_up(48 KiB * 2048 channels, 1 MiB) + ucode
reclaim`, clamped to the bare-metal minimum and `maxScrubbedHeapSizeMB`. The
pinned AD107 values are 7-MiB OS carveout, 8-MiB base, 55-MiB ucode reclaim,
and a 37-MiB minimum. The service has no registry override path, so its initial
heap override is zero; it also has no vGPU, retry, or resume state. AD107's
scrubber support bit is true, which leaves NVIDIA's `maxScrubbedHeapSizeMB`
at `UINT32_MAX` and avoids a pre-scrubbed-size clamp. The 265-MiB HAL maximum
applies only when a registry heap override is used, a path this service does
not implement. For 8 GiB usable FB, the calculated request is 167 MiB. The
service calculates anterior and posterior
reservation sizes from the kernel FB/VGA observation and validated image
extents, then feeds the request to the existing WPR V1 layout validator and
serializer.

The service creates the one-page WPR metadata DMA object after the formula
and layout validate. It removes its writable CPU alias, remaps read-only,
seals all object writes, and synchronizes the `DMA_DEVICE_READ` mapping. This
step now round-trip checks all 23 serialized WPR V1 fields against the
validated layout, requires the initial-boot/reserved/CrashCat/verified fields
to remain zero, compares the serialized 256-byte structure, and verifies the
rest of the DMA page is zero before sealing. This checks serialization only;
it does not authenticate the firmware or establish framebuffer placement. The
service still does not assert that the framebuffer interval is reserved or safely placed;
`wpr_fb_placement_ready`, MMIO authorization, reset ownership, GPU ownership,
and BME remain disabled. No SEC2 MMIO writes or firmware starts occur.

Scrubber execution remains a startup prerequisite. NVIDIA's AD107 boot path
allocates a scrubber ucode image during preparation and executes it before
normal bootstrap. This OS has not implemented that firmware allocation or
execution path. Metadata can be computed without running the scrubber, but
the GSP cannot safely start until the scrubber path, framebuffer placement,
and hardware ownership are implemented.

The SEC2 ucode fuse provider is no longer a weak unavailable stub. It checks
that `SYS_ABI_INFO` advertises
`KERNEL_ABI_FEATURE_SEC2_UCODE_FUSE_VERSION`, then calls only
`SYS_DEVICE_SEC2_UCODE_FUSE_VERSION` for the exact Device capability. The query
happens only after the service has created and sealed its `.fwimage` and
signature read-only DMA leases, so the kernel's exact device/domain/owner/
read-only lease/write-seal gate is satisfied without relaxation. After its
exact BAR0/MSI-X and Bus Master checks, the kernel may set only MSE if it is
clear; the service still has no PCI write right and the ABI exposes no
PCI-write or MMIO API. A missing
feature or rejected observation fails the stage before it builds a signature
selection; it never substitutes the profile's expected fuse value, a firmware
field, or a constant. The returned version selects a booter signature for the
CPU-only patch copy and is not signature authentication. WPR hardware-state
collection is a separate exact-device query; the initial WPR policy and heap
are computed from the matching source profile and kernel-observed layout.

OpenRM allocates the 256-byte `GspFwWprMetaV1` object in system memory and passes
its GPU-visible address to Booter Load; the object describes framebuffer
intervals such as `gspFwWprStart`. This service creates the same read-only DMA
payload from its computed initial-boot snapshot, but it still has no reserved
framebuffer placement or validated GSP boot handoff. A complete layout
snapshot and metadata IOVA alone do not authorize firmware execution. The
service has no hardware path to configure IMEM paging; the CPU-only initial
profile records the pinned AD107 default of zero. The stage builds and maps the
Radix3 table, removes its builder writable alias, seals the object, then
synchronizes it. NVIDIA's
1-MiB `ALIGN_DOWN` heap calculation can leave a sub-1-MiB tail gap before the
64-KiB-aligned GSP image offset; the validator accepts that source-defined gap.

The 620.85.02 profile accounts for 18,206 IOMMU pages and 4,502 broker pages,
with 18,206 firmware source pages; the source-plus-broker total is 22,708
pages. One additional page is reserved for the computed WPR metadata object.
The service compiled against the exact 620.85.02 GSP, UCODES, and AD102 boot
assets with `-Wall -Wextra -Werror` under
`build/nvidia-gsp-dma-stage-x86_64-ad107-wpr-heap167-20261206`. Its generated
`staging.json` keeps `gsp_boot_ready` false because framebuffer placement and
hardware execution remain gated. No test suite, QEMU, or GPU hardware
validation was run.

The v21 WPR placement planner now validates the relative framebuffer intervals
for the non-WPR heap, WPR region, VGA workspace, WPR heap, GSP image,
bootloader, and FRTS. It does not supply an absolute framebuffer base or prove
that any interval is reserved or visible to the GPU; the handoff gate remains
closed and `gsp_boot_ready` remains false.
The new kernel accessor and syscall dispatcher also compiled with the x86-64
kernel flags. The generated artifacts remain under ignored `build/` and are
not included in the boot image.

For the object-wide write seal change (ABI 1.38), 12 affected kernel objects
compiled for x86-64 and 12 for AArch64, including the MemoryObject and syscall
implementations. The v12 service compiled with `-Wall -Wextra -Werror`, linked,
and was converted with `llvm-objcopy`. The full x86 image build was stopped
during third-party builds before kernel compilation; no test suite, QEMU, or GPU
hardware validation was run.

For the SEC2 fuse accessor (ABI 1.42), the touched x86-64 `device.c` and
`syscall.c` compiled cleanly under `build/nvidia-ad107-sec2-fuse-mse-kernel`.
The MSE-aware, reordered compile-only service built under
`build/nvidia-gsp-dma-stage-x86_64-v18-mse-final2-compile-only`, and the
MSE-aware, reordered real 620.85.02 profile built under
`build/nvidia-gsp-dma-stage-x86_64-v18-mse-final2-real-620.85.02`, both fresh
directories with `-Wall -Wextra -Werror`. Parsing the generated binary manifest
showed seven resources: the exact PCI match with `read,dma`, five read-only
firmware blobs, and the write-only Memory Broker. It contained no `mmio_region`
or `mmio_bar` resource and no port-I/O grant. The accessor may set only MSE
inside its checked exact-device path; the service rights remain `read,dma` and
no PCI-write or MMIO API is exposed. `git diff --check` reported no
whitespace errors. No test suite, QEMU, hardware, firmware execution, GSP boot,
or GPU command was run, and nothing was committed or pushed.

This is a capability-backed GSP, UCODES, and AD102 boot-asset DMA
map/sync/unmap preparation phase, but Bus Master stays disabled throughout.
Consequently the GPU never reads these mapped buffers, no boot asset is
executed, and GSP is still not booted. It is not a GSP boot test or NVIDIA
hardware support. Firmware validation is against the local vendor assets; no
QEMU or physical-GPU execution has been performed. Direct UCODES mapping and
the page-aligned `.fwimage` copy avoid duplicate large objects while keeping
the unaligned ELF section offset out of Radix3 leaf PTEs. A later GSP start
slice still needs trusted chipset/Falcon sequencing, WPR metadata placement,
firmware execution, bounded boot
completion/RPC handling, and failure recovery. Display output and 3D support
also require the remaining kernel/display and user-space graphics stack.

## Upstream ABI references

- [NVIDIA `GspFwWprMetaV1` at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/arch/nvalloc/common/inc/gsp/gsp_fw_wpr_meta_v1.h): 256-byte Booter handoff layout used from Turing through Ada.
- [NVIDIA GA100 SEC2 fuse-version reader at pinned commit](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/f6913565e860631c94879f463d0f3e0a7e7da9e2/src/nvidia/src/kernel/gpu/sec2/arch/ampere/kernel_sec2_ga100.c): 1-based IDs 1..16, one dword at `NV_FUSE_OPT_FPF_SEC2_UCODE1_VERSION + 4 * (id - 1)`, and `HIGHESTBITIDX_32(raw) + 1` for nonzero raw.
- [NVIDIA GA100 fuse register definitions at pinned commit](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/f6913565e860631c94879f463d0f3e0a7e7da9e2/src/common/inc/swref/published/ampere/ga100/dev_fuse.h): `NV_FUSE_OPT_FPF_SEC2_UCODE1_VERSION` is `0x00824140`; UCODE16 is `0x0082417C`.
- [NVIDIA TU102/Ada WPR population at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/src/kernel/gpu/gsp/arch/turing/kernel_gsp_tu102.c#L134): sysmem metadata allocation and Booter argument; framebuffer carveout, VGA/MMU-lock boundary, margin, FRTS/boot/GSP offsets, heap alignment, and monitor offsets.
- [NVIDIA GA102 usable framebuffer size HAL at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/src/kernel/gpu/mem_sys/arch/ampere/kern_mem_sys_ga102.c): AD107-dispatched `NV_USABLE_FB_SIZE_IN_MB` read and MiB conversion.
- [NVIDIA v04 VGA workspace HAL at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/src/kernel/gpu/disp/arch/v04/kern_disp_0400.c) and [GA100 display-fuse HAL](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/src/kernel/gpu/arch/ampere/kern_gpu_ga100.c): AD107-dispatched VGA-base decoding and display-fuse polarity.
- [NVIDIA generated memory-manager HAL dispatch at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/generated/g_mem_mgr_nvoc.c): AD107 uses the no-MMU-lock stub, not the GA100 register reader.
- [NVIDIA non-WPR heap sizing at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/src/kernel/gpu/gsp/kernel_gsp.c#L488): GSP and PMU reservations plus 64-KiB alignment.
- [NVIDIA bare-metal GSP heap formula at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/src/kernel/gpu/gsp/kernel_gsp.c#L8647): usable-FB rounding, heap components, and minimum/max-scrubbed clamp.
- [NVIDIA GSP heap parameters at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/inc/kernel/gpu/gsp/gsp_fw_heap.h#L51): per-GiB, client allocation, and bare-metal bounds.
- [NVIDIA registry heap-override branch at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/src/kernel/gpu/gsp/kernel_gsp.c#L8775): HAL min/max are used only when an override is set.
- [AD107 GSP HAL dispatch at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/generated/g_kernel_gsp_nvoc.c#L246): scrubber support, 1-MiB GSP non-WPR portion, and fixed heap parameter defaults selected for AD107.
- [AD107 PMU reservation HAL dispatch at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/generated/g_gpu_nvoc.c#L2934): AD107 falls through to zero PMU non-WPR surface and misc reservations.
- [AD107 pre-scrubbed region HAL at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/generated/g_kernel_gsp_nvoc.h#L2086): 256-MiB pre-scrubbed top-FB value selected by the Ada HAL dispatch.
- [NVIDIA generated memory-manager constants at 620.85.02](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/generated/g_mem_mgr_nvoc.h): `GSP_CARVEOUT_NONWPR_ALIGNMENT` is 64 KiB.
- [Nouveau R535 GSP implementation](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/gpu/drm/nouveau/nvkm/subdev/gsp/rm/r535/gsp.c): explicit 4-KiB GSP pages and three-level Radix3 PTE construction.
- [Nouveau AD102 GSP implementation](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/gpu/drm/nouveau/nvkm/subdev/gsp/ga102.c) and [NVIDIA firmware extractor](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/main/nouveau/extract-firmware-nouveau.py): AD10x bootloader/booter extraction and firmware family selection.
- [Nouveau TU102/Ada-family booter container consumer](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/gpu/drm/nouveau/nvkm/subdev/gsp/tu102.c): `nvfw_bin_hdr`, HS header and load descriptor fields used by the structural booter parser.

# Windows driver reimplementation integration status

## Storport SList validation

The serialized Storport SList shim validates the entire chain against its
16-bit depth before modifying guest memory. Duplicate pushes, cyclic or
truncated chains, and result buffers overlapping any live entry are rejected.
The host suite covers these cases and verifies that rejected operations leave
the header unchanged. Concurrent guest execution remains outside this model.

## Storport request mapping and isolated NVMe checks

The current EXECUTE_SCSI path applies the same MapBuffers policy when building
an SRB, validating it, and handling scatter/gather queries. Mode 0 leaves
DataBuffer null. Modes 1 and 2 map non-read/write requests and leave it null
for read/write requests. The DMA address remains available through the
scatter/gather interface. Mode 3, IO_CONTROL and WMI requests remain outside
this path. See Microsoft's [Storport configuration reference](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/ns-storport-_port_configuration_information).

`scripts/run-windows-stornvme-qemu.ps1` now builds an isolated boot tree and
fails if the block endpoint is not registered. Supply a build-matched
10.0.26100.9974 driver with `-DriverPath` when the host's installed driver
has a different version. `-KernelImage` selects the kernel without changing
the shared ESP. Registration alone does not verify block I/O.

The 9974 StorNVMe image reports feature mask 0xC003B1B8. The default profile
rejects the two undocumented high bits. The explicit
`-ProbeOpaqueFeatureFlags` option retains them as metadata for experiments.
They grant no additional operations. The driver image used in this probe has
SHA-256 `0c93c92a08e1b4f3936643fc35204fe5dbe7a6b5d469bef27773cb6ff1e9be3d`.

Discovery supports checked DPC registration and serialized Storport lock
handles. A failed discovery discards its unused DPC registrations. The probe
also implements extended function 81, `StorPortDelayExecution`, using bounded
stalls for short delays and tick-rounded sleeps for longer passive delays.
Extended function 109 writes the current IRQL to checked guest storage.
See the [Microsoft delay contract](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportdelayexecution).
Discovery has a 180-second guest-clock deadline and periodic diagnostic samples.
It enables PCI bus mastering only while a kernel-authorized DMA mapping is
live, and disables it before discovery cleanup. The optional `-NativeDbt` flag
selects the existing x86 native translation backend for the probe.
The host tests cover DPC ownership, lock nesting, failure cleanup, private
SLists and bounded feature queries. The optional `-TraceNvme` flag records
selected QEMU NVMe events in the isolated test directory.

The experimental pre-find callback receives bounded PCI resources derived
from the kernel's cached device information. During passive initialization,
the runner can deliver a serialized interrupt at a DBT block boundary when
guest interrupts are enabled and no guest lock or elevated IRQL is held.
The interrupted CPU state is restored after the ISR returns. Guest memory and
device effects remain visible. Queued DPCs can also run at a quiescent
boundary during passive initialization with the interrupted state restored.
The runner uses the validated `HwMSInterruptRoutine` when supplied and passes
message ID zero for its single bound MSI. It falls back to `HwInterrupt` when
the miniport supplies no message routine. The implementation covers the
runner's single guest execution stream. See the [MSI callback contract](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nc-storport-hw_message_signaled_interrupt_routine).

### StorNVMe QEMU checkpoint

The pinned StorNVMe 10.0.26100.9974 image resolves all 25 imports in the
selected profile. With serialized DPC dispatch during passive initialization,
a four-CPU QEMU run with an IOMMU and native DBT completes Number of Queues
negotiation and services four interrupts. The miniport then reports
`Initialize perf options failed` and no block endpoint is registered. The
runner currently has no concurrent StartIo, DPC redirection, or interrupt
affinity ranges. Its performance query reports zero supported flags and
rejects attempts to enable them. The pinned miniport requires the first four
flags on this path. An earlier one-queue run also failed. Block I/O remains
unverified.

`scripts/run-windows-stornvme-qemu.ps1` enables bounded, read-only guest
state diagnostics for this test. Packaging other drivers leaves those
diagnostics disabled unless `--trace-stornvme` is supplied. The script
requires the pinned driver version. Windows servicing can replace the system
copy, in which case pass the matching test image using `-DriverPath`.
The AArch64 runner compiles with the interpreter, with hardware delegation
still unavailable on that architecture.

The AArch64 manifest generator accepts a single read-only, validated driver
module image alongside the memory broker and managed endpoint. A software-only
ARM64 runner was cross-compiled with the AMD64 guest image. PCI, MMIO and DMA
delegation for Windows drivers on AArch64 remain unavailable.

The bounded Storport DMA arena supports write-back allocations with checked
address limits, boundaries, exact frees and IOVA translation. In a four-CPU
QEMU NVMe probe, the 9974 miniport allocated DMA buffers and completed NVMe
Identify Controller and Identify Namespace commands. Discovery then reported
that processor information initialization failed, so the block endpoint was
not registered. This probe does not establish read/write support for StorNVMe.
The runtime exposes the scheduler's current CPU and online count through
`SYS_CPU_INFO` and implements a single processor group and memory node for
the corresponding Storport queries. Larger topologies require further work.

This note records the integration state of the supplied clean-room source tree.
The snapshot is already vendored under
[`third_party/windows-driver-reimpl`](../third_party/windows-driver-reimpl/)
and referenced by the x86-64 build. Its C files are reverse-engineering and
porting material; they are not a runnable replacement for arbitrary `.sys`
files.

## What the source tree contains

- The vendored snapshot contains 582 C files: 409 per-driver sources, the
  separate `ntoskrnl.c`, and 172 Win32 sources across 168 user-mode component
  directories. These are source-tree counts, not a measure of behavioral or
  API completeness.
- The external Downloads README is stale: it reports 232/425, while the
  vendored `STATUS.md` and workspace integration record report 409 driver
  sources and 38 work-order entries remaining. Treat those as project-reported
  counts, not independently verified completeness.
- The driver source build uses MinGW-w64 plus Windows DDK headers and produces
  AMD64 COFF objects. It does not by itself create OS-native ELF drivers or
  attach OS capabilities.
- The workspace adds a separate x86-64 translation/link step for
  `ntoskrnl.c`; AArch64 does not include that object.

## `ntoskrnl.c` is a model, not a linkable NT kernel

The vendored `src/ntoskrnl/ntoskrnl.c` is approximately 1.17 MB and 25,000
lines. It contains many private `Nk...` state-model routines and a 3,360-name
export manifest that classifies names by family and ordinal. The manifest
inventories the Windows kernel export surface; it does not implement those
exports. For example, the file declares `ExAllocatePool2` but does not define
WDM entry points such as `IoCreateDevice`, `IofCallDriver`, `KeInitializeEvent`,
`MmMapIoSpace`, or `PsCreateSystemThread`. Its own header documents gaps in
scheduling, memory management, object namespaces, and IRP behavior.

The OS compiles/translates this source and links it into the x86-64 kernel.
[`ntoskrnl_round1.c`](../kernel/src/arch/x86_64/ntoskrnl_round1.c) exposes a
bounded self-test entry point and binds the two unresolved I/O imports to
fail-closed stubs: `IoCreateDevice`
returns `STATUS_NOT_SUPPORTED`, and unexpected `IofCompleteRequest` traps.
Normal boot does not call that entry point. The broad `DriverEntry` diagnostic
remains disabled because its self-checks currently fail before reaching the
`IoCreateDevice` boundary. This is limited integration and does not mean the OS
can load `.sys` drivers.

The individual driver files also have varying depth. For example,
`src/storahci/storahci.c` labels itself skeleton-level and lists gaps in AHCI
registers, NCQ, FIS construction, hotplug, and link power management. A
successful MinGW compile proves source syntax/type consistency for that tool;
it does not prove the driver works on hardware or under this OS.

## OS integration boundary

The OS already has a native ring 3 driver path with Device capabilities,
MMIO/PIO leases, IRQ endpoints, and IOMMU-mediated DMA where supported. The
reimplementation sources must be adapted to that driver ABI or run behind a
separate Windows-driver compatibility host. They must not be compiled into the
host kernel merely because their names and headers resemble `ntoskrnl`.

The x86-64 PE process loader accepts only Windows GUI and console subsystems
for root applications. It rejects `IMAGE_SUBSYSTEM_NATIVE` before mapping the
image, in addition to rejecting DLL roots. Original Native `.sys` images use a
separate, opt-in Ring 3 DBT runner described below; they are never treated as
ordinary application roots.

The selected direction for original `.sys` binaries is a per-driver DBT+SFI
software compatibility sandbox with a versioned NT/WDM/WDF ABI runtime and a
capability-based device broker; see the [driver binary sandbox
specification](driver-binary-sandbox.md). A limited software prototype now
loads AMD64 Native PE images into a Ring 3 runner, executes `DriverEntry` and
`DriverUnload` through DBT, and registers a small NT profile. The current
profile supports a few RTL/pool imports, guest-local device-object
creation/deletion (device names are validated but not registered in a global
namespace), post-DriverEntry device finalization clearing
`DO_DEVICE_INITIALIZING` for linked devices, manifest-scoped single-BAR MMIO,
a serialized single-vCPU
spinlock/IRQL subset, and a module-library API for synchronous, single-stack
`IRP_MJ_CREATE`, `IRP_MJ_CLEANUP`, `IRP_MJ_CLOSE`, buffered
`IRP_MJ_DEVICE_CONTROL`, system-buffer `IRP_MJ_READ`/`IRP_MJ_WRITE`, and
`IRP_MJ_QUERY_INFORMATION` callbacks.
The callback API requires one `IofCompleteRequest` and rejects pending requests.
The boot runner now exposes a bounded synchronous endpoint service for device
discovery, open/close, buffered device-control, system-buffer READ/WRITE, and
QUERY_INFORMATION requests; an x86-64 Ring 3 client test exercises Null.sys
OPEN/WRITE/READ/QUERY_INFORMATION/CLOSE through this endpoint. The first PnP
prototype creates one guest-only synthetic PDO, invokes one verified
`DriverExtension.AddDevice` callback, and permits one FDO attachment. It then
builds a two-stack `IRP_MN_START_DEVICE` whose raw and translated resource lists
contain either only the manifest-authorized PCI BAR subrange or, for a
hardware-free manifest, an empty list. A single synchronous
`IoCallDriver`/`IofCallDriver`, or the bounded `IoForwardIrpSynchronously`
helper for the same start/remove request, is answered by the compatibility bus;
completion routines, general lower-driver forwarding, and pending/asynchronous
paths are rejected. A successful start with `DO_DEVICE_INITIALIZING` cleared
unlocks the bounded request endpoint.
This is not a complete operating device service. Remove/power IRPs, resource
rebalance, a real bus-driver stack, namespace, general MDL/direct or
UserBuffer-only read/write semantics, general WDM DMA, and general WDM
interrupt dispatch remain unavailable. Software-only PnP is supported: with no PCI/MMIO/DMA capability the runner synthesizes a guest PDO and uses empty resource lists, without adding general lower-bus dispatch or making a hardware-free driver's non-PnP I/O serviceable. A new software-PnP checkpoint is local `volume.sys`; host DBT tests complete DriverEntry, AddDevice, software-only START_DEVICE via `IoForwardIrpSynchronously`, and restricted PnP REMOVE plus DriverUnload, and the x86-64 QEMU runner reaches DriverEntry completed and endpoint request service active; a follow-up x86-64 QEMU run also verifies driver-control-service-requested orderly stop, restricted PnP REMOVE, and DriverUnload, with the runner exiting 0, followed by a driver-control-service OP_START restart after quiescence (second DriverEntry/endpoint-active cycle and RUNNING state). Its 7 imports are fully registered (the added `IoForwardIrpSynchronously` is bounded to the synthetic-PDO start/remove path), but its non-PnP dispatch still forwards to a lower PDO not modeled by the shim. Tracked runner FILE_OBJECT sessions support synchronous CLEANUP followed by CLOSE on explicit close, orderly stop, and opted-in group exit. A separate Storport-only x86 MSI
callback prototype is described below. The resource-list and forwarding model follows
Microsoft's [`IRP_MN_START_DEVICE`
contract](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/irp-mn-start-device)
and [PnP IRP forwarding sequence](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/passing-pnp-irps-down-the-device-stack),
but this prototype substitutes its synthetic bus for a real lower driver.
The module library also exposes a restricted synchronous
`IRP_MN_REMOVE_DEVICE` path. It accepts removal before or after start, requires
one lower call, detach-before-delete, an empty driver FDO list, and zero active
MMIO mappings before `module_stop()` may run `DriverUnload`. This follows
Microsoft's [remove handling requirements](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/handling-an-irp-mn-remove-device-request)
and [device-object deletion contract](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-iodeletedevice).
The x86 manager exposes manager-capability-gated `SYS_DRIVER_STOP` and
`SYS_DRIVER_START`; AArch64 accepts both operations only from its boot root
supervisor group. A stop request closes the runner's private service endpoint,
fails queued client calls, and injects a kernel-originated control message that
ordinary endpoint clients cannot forge (`sender_group_id` is kernel-written).
The runner closes sessions, performs restricted PnP remove, runs `DriverUnload`,
destroys the guest, and exits. The Windows packager opts in by marking private
endpoint slot 1 with `DRIVER_ENDPOINT_PRIVATE_ORDERLY_STOP` and
`DRIVER_ENDPOINT_PRIVATE_GROUP_EXIT_NOTIFY`. After App Manager observes that a
tracked application group is fully quiescent, the kernel notifies opted-in
runners; each matching file object receives `IRP_MJ_CLEANUP` followed by
`IRP_MJ_CLOSE` before its guest allocation is released. A `SYS_DRIVER_START` request reopens
the stable endpoint only after the old thread group is quiescent. No real `.sys`
has run end to end.
The 0x150 reference DEVICE_OBJECT layout is bound to the local NT 10.0.26100.9974 PDB profile; the package command
must select that exact target, and other builds are rejected until they have
their own measured ABI profile. The `IO_STACK_LOCATION` size currently comes
from the local WDM header and has not been checked against that target PDB. No
real `.sys` has been run end to end. This C reimplementation snapshot remains
diagnostic/porting material and does not supply the binary-driver runtime.

The vendored sources are integrated as build inputs and a diagnostic model.
The DBT runner is a separate prototype; individual `.sys` loading has only
bounded image and ABI coverage, and general Windows driver operation remains
unimplemented.

The `NT_IO_DEVICE_10_0_26100_9974` profile's trusted `storport.sys` provider
includes `StorPortGetDeviceBase`, `StorPortFreeDeviceBase`, and
`StorPortStallExecution`. Device mapping accepts only `PCIBus`, the assigned
BDF's bus number, memory-space requests, and a range wholly inside the one
manifest-authorized BAR slice. It uses the same guest MMIO mapping table as
`MmMapIoSpace`; free requests can release only a mapping returned to that
guest. PIO and arbitrary BAR/physical mappings remain unavailable. Microsoft's
documented Storport contract restricts the routine to system-assigned
resources ([`StorPortGetDeviceBase`](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportgetdevicebase));
the manifest BAR slice is the compatibility runtime's explicit assignment.
The stall shim uses ABI 1.27's `SYS_CLOCK_STALL_US`, which locally masks IRQs
while a calibrated x86 TSC or AArch64 architectural counter busy-waits for at
most 100 microseconds; longer calls fail closed. Microsoft recommends
minimizing stalls (typically below 50 microseconds) and limits DPC stalls to
100 microseconds ([`KeStallExecutionProcessor`](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kestallexecutionprocessor),
[`Storport verification`](https://learn.microsoft.com/en-us/windows-hardware/drivers/devtest/dv-storport-verification)).

The Storport runner now has a narrow hardware initialization path. It retains
the validated BAR lease and workspace after `HwFindAdapter`, creates a private
IRQ endpoint, requests one MSI capability for the manifest-assigned PCI device,
and invokes `HwInitialize` at a fixed synthetic DIRQL. The runner polls that
endpoint, serializes each delivered interrupt through the verified
`HwInterrupt` callback, and acknowledges the kernel IRQ only after the callback
returns with a valid BOOLEAN result. Orderly stop drains and unbinds that route,
keeps PCI bus mastering disabled, then permits `DriverUnload`. This route is
x86-only; it does not model a hardware-derived Windows IRQL, shared or threaded
interrupts, or concurrent callbacks. It serializes the configured Storport DPC
and spin-lock paths. `StorPortNotification` supports `QueryTickCount`, the
required DPC/spin-lock operations, and a one-active-SRB `RequestComplete`
check; other notification types fail closed. The runner now builds one checked SRB at a
time and passes it through `HwStartIo`; it probes capacity, registers the
manifest-authorized block endpoint, and maps each request object only into the
guest DMA aperture and the selected device's IOMMU domain. Supported commands
are READ(16), WRITE(16), and SYNCHRONIZE CACHE(10), with one SG element and a
ten-second completion deadline. It closes the endpoint before orderly device
teardown. The path supports a bounded serialized DPC queue and one active
SRB; it still lacks Storport's general request queues, shared/threaded IRQs,
concurrent callbacks, and general SCSI command coverage. Although all 24
`storahci.sys` import names resolve in the static profile, that is not evidence
of working storage I/O. A QEMU run now executes the unmodified Windows
`storahci.sys` through `HwFindAdapter`, `HwInitialize`, `HwBuildIo`, and into
the `HwStartIo` request path on a QEMU AHCI controller with a present SATA
link (`PxSSTS=0x113`, DET=3). It does not yet discover a device or complete a
SCSI request.

### StorAHCI command-table failure trace (historical)

The current QEMU snapshot records `PxCLB=0x40000` and `PxCI=0x2`, so the
miniport issues command slot 1. The command-list DMA snapshot shows slot 1's
header flags/PRDTL (`DW0=0x00010005`) but a zero CTBA at header offsets `+8`
and `+12`; the slot-0 CTBA is `0x40500`. QEMU then reports VT-d reads from
IOVA `0x0..0x7c` and an all-zero command FIS. The fault is therefore before
ATA IDENTIFY; this trace contains no IDENTIFY command and does not demonstrate
disk access.

Runtime diagnostics also confirm that StorAHCI calls
`StorPortGetPhysicalAddress` for SRB-null pointers inside the allocated
uncached common-buffer window. The shim returns the corresponding contiguous
IOVA (`0x40000 + offset`) and the remaining mapped length, with bounds and
read/write mapping checks. This corrects the common-buffer API lifetime so
the exact owned allocation can be queried during FindAdapter or later adapter
callbacks; it does not explain the missing slot-1 CTBA, which remains
unresolved in that earlier run. Subsequent tracing found that the table lives
in a per-SRB extension DMA allocation, separate from the common command-list
allocation; the old debug reader incorrectly assumed both shared one DMA
region. Do not use the old zero-FIS report as evidence about the newer run.

### Latest StorAHCI QEMU trace (2026-12-07)

The runner now gives the active SRB's 10,784-byte miniport extension a separate
device-visible DMA backing. The checked `StorPortGetPhysicalAddress` call for
the miniport extension returns IOVA `0x2100`; StorAHCI writes that value into
slot 1 CTBA. The passive AHCI trace was corrected to find command tables by
IOVA across all currently installed DMA regions and to report unavailable
tables/PRDTs explicitly. It now reads the actual slot-1 FIS as
`27 80 EC 00 00 00 00 A0 ...` (Register H2D, ATA IDENTIFY DEVICE) and the first
PRDT as IOVA `0x45000`, 512 bytes.

QEMU confirms the command-table IOVA is translated (`0x2000 -> GPA 0x2008000`),
prepares the 512-byte PRDT, completes the ATA command, raises PSS/DHRS, and
delivers MSI vector 96. The guest receives the IRQ and runs the Storport DPC;
the target record reaches kind 1. The original REPORT LUNS SRB remains active,
however: completion count is zero, and the probe times out at stage 12 with
SRB stage 8. The last Storport notification in the failed run is
`ReleaseSpinLock` (`0x1004`); no `RequestComplete` was observed. Therefore the
notification trace for the active SRB is exactly
`AcquireSpinLock`, `ReleaseSpinLock`, `AcquireSpinLock`, `ReleaseSpinLock`,
`IssueDpc` (`0x1002`); it contains neither `NextRequest` (`1`) nor
`RequestComplete` (`0`). The runner was updated to drain the bounded serialized
DPC queue (up to 32 callbacks with per-callback fuel/deadline checks) after an
interrupt. A repeat QEMU run still timed out at the same stage with the same
five notifications, one serviced IRQ, and zero SRB completions. This rules out
a queued follow-up DPC being stranded by the one-callback service path. The
remaining blocker is a StorAHCI post-IDENTIFY state/callback condition; do not
re-dispatch or complete the original SRB in the runner without a guest-issued
Storport signal. The trace still does not establish successful SCSI discovery
or a registered block device.

### StorAHCI post-IDENTIFY callback trace (2026-12-07)

The last bounded diagnostic run used
`powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-windows-storahci-qemu.ps1 -ReuseBootImage -TraceAhci -WaitSeconds 120`.
It timed out at probe stage 12 / SRB stage 8 with target kind 1 and zero SRB
completions. Temporary interpreter-only tracing of the StorAHCI helper showed
the active SRB at `0x77cf0`, target extension at `0x39810`, and its aligned
miniport context changing from flags `0x101`, state code `0xff`, callback
`0x10480` to flags `0`, state code `0xec`, and callback `0` during DPC work.
At RVA `0x4a21`, the target state record points to guest address
`0xffff800000000100`; RVA `0x4a30` observes `EBP=0x101` after the equality
check, and the target reaches kind 1 at `+0x18`. The same DPC then enters
StorAHCI RVA `0x10480` with RCX=`0x39810`, RDX=`0x77cf0`, R8=`0x248de8`; it
returns and the runner drains the DPC queue, but the active SRB remains
uncompleted.

Static analysis shows RVA `0x10480` is a StorAHCI SRB/SRBEX parser and state
helper, not an OS completion callback. Its direct call sites are RVAs
`0x17fe6`, `0x1981a`, and `0x277e2`; callers continue with their own state
checks. The routine's imported calls resolve to `StorPortGetUncachedExtension`
and `StorPortExtendedFunction`, not `StorPortNotification`. StorAHCI's direct
`RequestComplete` call is at RVA `0x66db` (notification type 0), guarded by
the SRB extension's `+0x1104` bit `0x400`, callback field `+0x2968`, and
special built-in state-slot exclusions. The observed path had a nonzero
callback and instead queued an `IssueDpc` (type `0x1002`); no type-0
`RequestComplete` or type-1 `NextRequest` appeared in the five-entry
notification trace. `StorPortCompleteRequest` is not imported. The run does not
support adding a synthetic completion or changing the DPC ABI; the next
unresolved point is the driver's post-callback queue/state transition that
should produce a Storport completion signal.

A follow-up read-only runner snapshot was added at the precise boundary after
the StorAHCI ISR returns and before the queued DPC starts, then repeated after
the DPC drains. For the active REPORT LUNS SRB, the aligned miniport context
before DPC had `+0x1100=0x101`, `+0x1104=0x2`, `+0x110e=0xec`, and
`+0x2968=0x10480`; its operation buffer was `0xffff700000005900`, length 512,
and target slot 1. The selected target was already kind 1, with `+0x24=0`.
After DPC, `+0x1100` was cleared to 0, `+0x1104` remained 2, `+0x110e` remained
`0xec`, and the callback pointer was cleared; the target remained kind 1 and
its `+0x24` state changed to `0x200`. The selected queue entry changed from
zeroed fields to signature `0x53494444` with its following three qwords equal
to `0x2020202020202020`; the six adapter queue-state words were
`[0, 234816, 0, 1, 4, 0]` both before and after. These observations show the
driver callback and DPC state transition ran, but they do not explain the
queue-entry signature's semantics or produce an SRB completion. The same run
still timed out at block-probe stage 12 / SRB stage 8 with zero completions;
the runner did not synthesize a completion or write guest state.

The kernel block registry keeps an endpoint-backed device slot after its
service thread exits, closes the old endpoint, fails queued calls, and marks
the service offline.
A restarted service can rebind the same manifest-authorized device ID only
when sector size and capacity match the original registration. Each active
request holds a temporary endpoint reference so rebinding cannot free an
endpoint while a call is using it. This restart behavior is kernel-side only;
the Windows runner now optionally registers and serves a block device when its
package includes the manifest-issued authority from `--block-device-id` plus
the required PCI, MMIO, and DMA resources. The authority capability is
appended after existing memory, endpoint, PCI, and MMIO capabilities, so
existing capability indices stay stable.

After adapter initialization and PnP start, the runner probes capacity with
READ CAPACITY(16), falling back to READ CAPACITY(10), then registers the
endpoint. It maps each granted block-request MemoryObject only into the
assigned device's IOMMU domain and a temporary guest DMA aperture, submits one
READ(16), WRITE(16), or SYNCHRONIZE CACHE(10) SRB, and waits for the matching
`RequestComplete`. `StorPortGetScatterGatherList` exposes one element for that
request only; success also requires a good SRB/SCSI status and an exact
`DataTransferLength`. On completion, the runner first disables PCI Bus Master,
removes the guest aperture, unmaps DMA and CPU views, revokes its transferred
capability, then replies. Bus Master is enabled only while an IOMMU lease is
live (request data for reads/writes, or the Storport common buffer for flush).
The ten-second deadline covers `HwStartIo`,
the ISR callback, and completion waiting; expiry fail-stops the runner so the
device cannot retain access to released pages.

This remains a narrow x86-64 PCI/MSI Storport path: one active SRB, one SG
element, no Storport queue, no DPC or threaded/shared IRQ support, and no
general SCSI command set. The earlier QEMU trace failed before real block I/O;
the 2026-12-08 result below supersedes that specific failure but does not
establish arbitrary `.sys` compatibility.

### StorAHCI READ(16) QEMU validation (2026-12-08)

The StorAHCI-only profile now issues one real `block_device_read(2, 2, 1)` and
waits for the guest-side test result instead of stopping at DriverEntry. The
runner removes the request MemoryObject's writable CPU mapping before creating
the `DMA_DEVICE_WRITE` lease, then restores a read-only alias for the owning
runner group. The DBT DMA aperture permits a read-only region, and the SRB
`DATA_IN`/`DATA_OUT` flags drive separate access checks; the kernel's existing
DMA lease exclusion was not weakened. Local WDK `srb.h` confirms the x64 SRB
Flags field at offset `0x0C` and `SRB_FLAGS_DATA_IN=0x40`,
`SRB_FLAGS_DATA_OUT=0x80`.

The isolated QEMU run completed READ(16) CDB `0x88` for 512 bytes with SRB
success, SCSI status 0, and exact transfer length 512. The block endpoint
replied success; the kernel verified LBA2 bytes 56..57 as `53 EF` (ext2 magic
`0xEF53`). Evidence is in
[`build/qemu-x86-windows-storahci.log`](../build/qemu-x86-windows-storahci.log):
`windows StorAHCI block SRB result = 0`, `sector 2 read rc=0`, and
`READ(16) sector 2 ext2 magic PASS`. The success path removed the guest DMA
aperture, unmapped the IOMMU lease and CPU alias, revoked the transferred
capability, then replied to the kernel. Timeout/failure remains fail-stop so
potentially active DMA backing is retained until runner group teardown. This
validates one read on the configured QEMU StorAHCI path only. A separate
WRITE(16) diagnostic is recorded below; other controllers and arbitrary `.sys`
drivers remain unverified.

### StorAHCI WRITE(16) payload diagnostic (2026-12-08)

An isolated QEMU run wrote LBA 4095 only in a timestamped copy of
`build/ext2-demo.img`. Before `HwStartIo`, the runner's CPU mapping and DBT
guest mapping both contained the expected pattern (`qword0=0xA77A1D30CAEF80A5`,
`qword1=0x8DA0471A30D5EA8F`); both mappings still matched after the `.sys`
reported successful SRB completion. A monitor snapshot taken immediately
after WRITE completion and before the readback showed the same pattern at
translated guest physical address `0x01fc5000` (the request's IOVA `0x1000`),
so the test payload and IOMMU translation reached the guest DMA page. The
QEMU's NCQ trace parses the command as one sector at LBA `0xFFF`, then records
`dma_blk_io` with `to_dev=1`, a 512-byte `blk_co_pwritev` at byte offset
2,096,640, and `ret=0`. A monitor-side `qemu-io` read at the WRITE-completion
pause, before the guest's readback, already sees sixteen zero bytes. The
following READ(16) also completed successfully but returned zeros, and the
private image remained zero. `info block` identifies the active raw backend as
the timestamped clone and `info blockstats` reports one 512-byte write. The
QEMU IOTLB trace for the WRITE's request IOVA `0x1000` reports leaf value
`0x2005002`, with write permission but no device-read permission. The runner
requested `DMA_DEVICE_READ` for this WRITE; the current kernel maps that to VT-d
read bit 0, so the observed effective IOTLB permission does not match the
request. A separate qemu-io control write/read on the same disposable image
succeeded, confirming that the raw file accepts writes. It remains unproven
whether the stale permission comes from IOVA reuse/IOTLB invalidation or from
the live VT-d page table; do not count this as a successful disk write.
Evidence is preserved in
[`ahci-write-completion-snapshot.txt`](../build/windows-storahci-qemu/ahci-write-completion-snapshot.txt),
[`ahci-trace.log`](../build/windows-storahci-qemu/ahci-trace.log), and
[`qemu-x86-windows-storahci.log`](../build/qemu-x86-windows-storahci.log).
The monitor's immediate backend read is included in the completion snapshot;
the QEMU stderr capture is
[`qemu-stderr.log`](../build/windows-storahci-qemu/qemu-stderr.log) (empty).
The private test image is
[`storahci-write-test-20261208-074147.img`](../build/windows-storahci-qemu/storahci-write-test-20261208-074147.img);
the original `build/ext2-demo.img` SHA-256 remained
`D8E6DECA9756F77AA9ACE32BEF3FDBC6A5EA1AA629E1EA9C9AC6AA6B5DE0F1CB`.

## Static audit of real driver imports

[`audit-windows-driver-imports.py`](../scripts/audit-windows-driver-imports.py)
walks a real AMD64 Native PE import table and compares each import with the
selected built-in shim table in `driver_compat_windows_shims.c`. It does not
execute the driver, inspect all call paths, prove ABI layout compatibility, or
establish device safety. An import marked registered only means its name is
present in that profile; the shim's limited semantics and runtime preconditions
still apply.

On the development host, the Windows `Null.sys` image has 27 imports and all
27 are registered in `NT_IO_DEVICE_10_0_26100_9974`; the `SeExports` data
symbol is supplied from a synthetic read-only guest data region. Feature
configuration and usage imports resolve to a disabled-feature profile:
queries and provider registrations return `STATUS_NOT_SUPPORTED`, while
reporting, unregister, and change-stamp operations are guest-local no-ops.
The ACL/security-descriptor and `MmPageEntireDriver` function shims validate
bounded guest SID/ACL/security-descriptor structures; they do not enforce
object access control. The host test `windows_null_se_exports` loads the local
`Null.sys` into a DBT guest, seeds its security cookie, executes `DriverEntry`,
and observes NTSTATUS 0 with the module in the ACTIVE state; CREATE, CLOSE,
READ, WRITE, QUERY_INFORMATION, and DriverUnload callbacks are captured. After successful entry
the module finalizes the driver's device chain by clearing
`DO_DEVICE_INITIALIZING`, matching the Windows I/O manager, and the test
validates the flag removal and rejects malformed chains. It then dispatches
CREATE and CLOSE requests through the bounded synchronous IRP service, both
completing with NT_SUCCESS, and executes a
CREATE→WRITE→READ→QUERY_INFORMATION→CLOSE sequence: WRITE of an 8-byte
SystemBuffer succeeds with Information=8; READ completes with
`STATUS_END_OF_FILE` (`0xC0000011`) and Information=0; class-5 query of 24
bytes succeeds with Information=24 and reports zero allocation/EOF, one link,
and no delete-pending/directory flags. Invalid READ/WRITE/query buffer, length,
and control-code combinations are rejected; READ/WRITE are limited to a
validated SystemBuffer at offset zero and do not model MDL/direct or
UserBuffer-only I/O. An x86-64 Ring 3 client process in a
QEMU/OVMF OS test image then connected to the runner endpoint: the driver
manager accepted `manifest:driver:windows-null` (id 65001) and the client
manifest `manifest:driver:windows-null-io-test` (id 65002, with an
`endpoint_manifest` grant for Null's private slot 1 and a grantable memory
broker). The client queried one device and completed OPEN (dispatch/io 0/0),
WRITE (0/0, Information=8), READ (`STATUS_END_OF_FILE`/`0xC0000011`,
Information=0), QUERY_INFORMATION (0/0, Information=24), and CLOSE (0/0),
ending with `windows driver endpoint IO test: PASS`; the system reached M9/M10.
Evidence is in `build/windows-null-import-audit-seexports.txt`,
`build/windows-null-seexports-driverentry.log`,
`build/windows-driver-compat-host-round22.log`, and
`build/windows-null-qemu/serial-null-io.log`. The QEMU test used an existing
full test image, a temporarily staged runner, and a test client that is not
yet integrated into the default startup/build profile; conflicting built-in
`ahci-dma-test`/`cherryusb-host` manifests were removed. The OS path verified
OPEN/WRITE/READ/QUERY_INFORMATION/CLOSE with a validated SystemBuffer; READ/
WRITE are limited to offset zero and QUERY_INFORMATION was verified only for
class 5. Other read/write semantics, device-control callbacks, and unloading
remain unexercised; AArch64-host Null.sys startup and endpoint I/O are now
verified separately. Another local driver, `volume.sys`,
now reaches ACTIVE in host DBT with all 7 imports resolved; the host test runs
AddDevice, a software-only START_DEVICE through `IoForwardIrpSynchronously`,
and restricted PnP REMOVE plus DriverUnload, then destroys the guest.
The x86-64 QEMU runner accepts `manifest:driver:windows-volume` (id 65100), logs
DriverEntry completed and endpoint request service active, and reaches M9/M10.
Software-only PnP synthesizes a PDO with empty resource lists; host-side bus/PDO
tagged allocations now use HALTED-permitted quiescent heap helpers. volume.sys
non-PnP I/O is not supported because it forwards to a lower PDO that the bounded
shim does not model. The x86-64 QEMU path now verifies manager-requested orderly
stop/remove/DriverUnload for volume.sys through the Ring 3 driver-control service
(runner orderly stop completed and exit status 0), and then verifies an OP_START
restart after the old group quiesces (manager started manifest, second
DriverEntry/endpoint-active cycle, RUNNING restored). The test client now repeats
that stop/start lifecycle for three full cycles, yielding four DriverEntry and
endpoint-active cycles in total (initial plus three restarts); other software PnP
drivers and AArch64-host volume PnP/I/O paths remain untested. AArch64-host
Null.sys startup and SystemBuffer endpoint I/O are verified separately in the
Null.sys section; AArch64-host volume.sys startup/DriverEntry/endpoint-active
and a one-cycle orderly stop/restart are verified separately in the volume.sys
section; remaining AArch64 driver paths (PnP START/REMOVE, non-PnP I/O,
endpoint clients, Storport and real hardware) remain unverified.
Evidence is in
`build/windows-driver-compat-host-round23.log`,
`build/windows-driver-compat-host-round31.log`,
`build/windows-volume-import-audit.txt`,
`build/windows-volume-qemu/serial-volume.log`,
`build/windows-volume-qemu/serial-volume-stop.log`,
`build/windows-volume-qemu/serial-volume-stop-second.log`,
`build/windows-volume-qemu/serial-volume-restart.log`,
`build/windows-volume-qemu/serial-volume-restart-second.log`,
`build/windows-volume-qemu/run-volume-stop.log`,
`build/windows-volume-qemu/run-volume-stop-second.log`,
`build/windows-volume-qemu/run-volume-restart.log`,
`build/windows-volume-qemu/run-volume-restart-second.log`,
`build/windows-volume-multicycle/serial-volume-multicycle-pass1.log`,
`build/windows-volume-multicycle/serial-volume-multicycle-pass2.log`,
`build/windows-volume-multicycle/run-volume-multicycle-pass1.log`,
`build/windows-volume-multicycle/run-volume-multicycle-pass2.log`,
`build/kernel-round44-driver-stop.log`, and
`build/windows-driver-stop-test-build-multicycle.log`. An
earlier WDK `virtualstoragevss.sys` audit covered 71 imports, of which 15 were
registered and 56 missing, including
`WMILIB.SYS!WmiSystemControl`, power/PnP, events, MDLs, work items, and
resource APIs; that sample was not re-audited after the security shim
addition and has not been executed by the OS.

These images also showed that a native `.sys` must not be required to carry
the PE `IMAGE_FILE_DLL` flag. The package gate and DBT image preparer now
require an AMD64 executable image with the Native subsystem and a valid entry
point instead; the separate Win32 root-process loader continues to reject
Native-subsystem images. Passing this file-format gate does not imply that the
driver's imports or runtime behavior are supported.

The local Windows `wmiacpi.sys` sample is FileVersion `10.0.26100.1150`, while
the implemented `NT_IO_DEVICE` profile is pinned to `10.0.26100.9974`. Its
import audit against the 9974 profile is therefore a diagnostic comparison,
not a matching-profile compatibility result; it still has 13 unresolved
imports and must be rejected before `DriverEntry`. Disassembly of the 1150
sample verifies the x64 call ABI at RVA `0x145D`/`0x147A`, the
`PoStartNextPowerIrp` then `PoCallDriver` order, and the `CurrentLocation` /
`CurrentStackLocation` advance. This does not establish that the full 1150 NT
object layouts match the 9974 PDB profile. Keep 1150 unsupported until a
build-matched PDB/header profile and import/runtime audit exist. The narrow
synthetic PDO D0-query host test validates only the shim contract; it is not a
WMIACPI load or ACPI power-transition test.

## MMIO lease teardown

After a Linux module's `.exit` hook or a Windows driver's `DriverUnload` has
halted, its runner explicitly unmaps any remaining registered MMIO regions
before destroying the guest. Windows module destruction also rejects a
nonempty mapping table. This handles drivers that omit `iounmap` or
`MmUnmapIoSpace` during orderly shutdown. If explicit cleanup fails, the
runner aborts; the kernel then removes mappings owned by the exiting runner
thread. This lifecycle cleanup does not broaden the supported driver ABI or
prove device behavior safe at runtime.

## Bounded MSI-X routes and Storport

Kernel ABI 1.57 adds `SYS_IRQ_MSI_INFO`. It returns versioned metadata for an
owned, bound MSI route. The x86 implementation reports the programmed APIC
address, vector and MSI-X table index. The global IRQ pool is limited to eight
MSI slots, which may be shared by multiple devices.

The Windows runner can bind up to eight messages for a miniport that registers
a message interrupt callback. Each route has a private endpoint. The runner
passes the delivered table index to the callback and acknowledges the matching
IRQ. `StorPortGetMSIInfo` returns metadata for the bound routes. The runner
captures the miniport's interrupt synchronization mode and supports paired
per-message Storport spin-lock calls with bounded IRQL tracking. It rejects
recursive acquisition of the current ISR's message and mismatched releases.
Callbacks remain serialized. Interrupt affinity ranges, DPC redirection and
concurrent StartIo remain unimplemented.

Storport DPCs can now be queued once again while their callback is running.
The serialized dispatcher skips that entry until the current invocation ends,
then uses the newly queued arguments. Duplicate queue requests remain rejected.
The host DPC test covers requeue, duplicate suppression and dispatch ordering.
The queue behavior follows the documented
[StorPortIssueDpc](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportissuedpc)
and [KeInsertQueueDpc](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-keinsertqueuedpc)
contracts within the runner's serialized execution model.

The isolated StorAHCI QEMU test passed initialization, block registration and
a real READ(16) of the ext2 magic with the pinned 10.0.26100.9974 image. Build
the test kernel with `scripts/build-x86_64-kernel-isolated.ps1 -StorAhciQemuTest
-OutputDirectory build/x86-storahci-isolated-kernel`, then run
`scripts/test-windows-storahci-isolated-qemu.ps1 -DriverPath <pinned-image>`.
The script verifies the image hash and uses a private writable disk copy and
read-only boot tree. The host Windows installation may contain a newer driver.

For a write and readback test, build with `-StorAhciWriteReadback` and run
`scripts/test-windows-storahci-isolated-qemu.ps1 -WriteReadback -Accel whpx`
with the matching `-KernelImage` and pinned `-DriverPath`. The test verifies
that LBA 4095 belongs to a free ext2 block, checks the written sector in the
private disk after QEMU exits, and checks that the source image is unchanged.
Four-CPU WHPX and TCG runs passed READ(16), WRITE(16) and readback. Earlier
TCG runs timed out in the DPC because each guest step entered the scheduler.
The runner now checks the deadline and yields every 64 bounded steps. The
guest fuel limit remains in force, and time-sensitive Storport calls read the
current clock when they run. The host test covers a pause after a stale clock
sample.

The pinned Windows StorNVMe 10.0.26100.9974 sample successfully allocated and
released five routes in QEMU using the opt-in `-ProbeMsixRoutes` diagnostic.
Its initialization still fails after the performance-options query. The
query returned version 8 with flags zero; the sample requires performance
features the runner does not yet implement. No Windows StorNVMe block endpoint
was registered in that run. The per-message lock changes were also tested with
the pinned sample using `-ProbeOpaqueFeatureFlags -ProbeMsixRoutes`. Five routes
were verified, and initialization still stopped at the performance-options
check. The new lock paths are covered by host tests; this run did not exercise
them in the miniport. The pinned image checks all four low flag bits after the
successful query. The runner currently returns zero supported flags. Performance
negotiation during `HwInitialize` is now included in the bounded trace.

The separate native NVMe probe configures an I/O completion queue for MSI-X
message 1, waits for its interrupt and checks the DMA-read ext2 superblock.
It uses a read-only disk and an isolated boot tree. Reproduce from a workspace
with the existing kernel libraries and boot artifacts:

```powershell
powershell -NoProfile -File scripts/build-x86_64-kernel-isolated.ps1 -OutputDirectory build/isolated-msix-verify
powershell -NoProfile -File scripts/test-nvme-msix-routes-qemu.ps1 -KernelImage build/isolated-msix-verify/kernel.elf -Accel whpx
powershell -NoProfile -File scripts/test-windows-driver-compat-host.ps1
```

The isolated build reads libraries from `build/x86_64` by default. The QEMU
probe reads boot artifacts from `esp` and `build/ext2-demo.img`, and writes
its artifacts under `build/nvme-msix-routes`. Use `-Accel tcg` where WHPX is
unavailable. The native probe validates device interrupt delivery and DMA. It
does not exercise a Windows miniport's message callback on hardware.

# Windows driver reimplementation integration status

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
profile supports a few RTL/pool imports, guest-local unnamed device-object
creation/deletion, manifest-scoped single-BAR MMIO, a serialized single-vCPU
spinlock/IRQL subset, and a module-library API for synchronous, single-stack
`IRP_MJ_CREATE`, `IRP_MJ_CLEANUP`, `IRP_MJ_CLOSE`, and buffered
`IRP_MJ_DEVICE_CONTROL` callbacks.
The callback API requires one `IofCompleteRequest` and rejects pending requests.
The boot runner now exposes a bounded synchronous endpoint service for device
discovery, open/close, and buffered device-control requests. The first PnP
prototype creates one guest-only synthetic PDO, invokes one verified
`DriverExtension.AddDevice` callback, and permits one FDO attachment. It then
builds a two-stack `IRP_MN_START_DEVICE` whose raw and translated resource lists
contain only the manifest-authorized PCI BAR subrange. A single synchronous
`IoCallDriver`/`IofCallDriver` to that PDO is answered by the compatibility bus;
completion routines and pending/asynchronous paths are rejected. A successful
start with `DO_DEVICE_INITIALIZING` cleared unlocks the bounded request endpoint.
This is not a complete operating device service. Remove/power IRPs, resource
rebalance, a real bus-driver stack, namespace, read/write, general WDM DMA,
and general WDM interrupt dispatch remain unavailable. Tracked runner FILE_OBJECT sessions support synchronous CLEANUP followed by CLOSE on explicit close, orderly stop, and opted-in group exit. A separate Storport-only x86 MSI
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
interrupts, DPCs, or concurrent callbacks. `StorPortNotification` supports
`QueryTickCount` and a one-active-SRB `RequestComplete` check; other
notification types fail closed. The runner now builds one checked SRB at a
time and passes it through `HwStartIo`; it probes capacity, registers the
manifest-authorized block endpoint, and maps each request object only into the
guest DMA aperture and the selected device's IOMMU domain. Supported commands
are READ(16), WRITE(16), and SYNCHRONIZE CACHE(10), with one SG element and a
ten-second completion deadline. It closes the endpoint before orderly device
teardown. The path still lacks Storport queues, DPCs, shared/threaded IRQs,
concurrent callbacks, and general SCSI command coverage. Although all 24
`storahci.sys` import names resolve in the static profile, that is not evidence
that this driver initializes or runs on hardware. No real `.sys`, guest
callback, QEMU, or hardware run has validated this path.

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

This is still a narrow x86-64 PCI/MSI Storport path: one active SRB, one SG
element, no Storport queue, no DPC or threaded/shared IRQ support, and no
general SCSI command set. Neither this path nor arbitrary `.sys` compatibility
has been validated by a build, guest run, QEMU, or hardware run.

## Static audit of real driver imports

[`audit-windows-driver-imports.py`](../scripts/audit-windows-driver-imports.py)
walks a real AMD64 Native PE import table and compares each import with the
selected built-in shim table in `driver_compat_windows_shims.c`. It does not
execute the driver, inspect all call paths, prove ABI layout compatibility, or
establish device safety. An import marked registered only means its name is
present in that profile; the shim's limited semantics and runtime preconditions
still apply.

On the development host, the Windows `Null.sys` image has 27 imports; 15 are
registered in `NT_IO_DEVICE_10_0_26100_9974` and 12 are missing. Feature
configuration and usage imports resolve to a disabled-feature profile:
queries and provider registrations return `STATUS_NOT_SUPPORTED`, while
reporting, unregister, and change-stamp operations are guest-local no-ops.
The remaining gaps include ACL/security-descriptor APIs, the `SeExports` data
import, and `MmPageEntireDriver`. The WDK
`virtualstoragevss.sys` image has 71 imports; 15 are registered and 56 are
missing, including `WMILIB.SYS!WmiSystemControl`, power/PnP, events, MDLs,
work items, and resource APIs. Neither image has been executed by the OS.

These images also showed that a native `.sys` must not be required to carry
the PE `IMAGE_FILE_DLL` flag. The package gate and DBT image preparer now
require an AMD64 executable image with the Native subsystem and a valid entry
point instead; the separate Win32 root-process loader continues to reject
Native-subsystem images. Passing this file-format gate does not imply that the
driver's imports or runtime behavior are supported.

## MMIO lease teardown

After a Linux module's `.exit` hook or a Windows driver's `DriverUnload` has
halted, its runner explicitly unmaps any remaining registered MMIO regions
before destroying the guest. Windows module destruction also rejects a
nonempty mapping table. This handles drivers that omit `iounmap` or
`MmUnmapIoSpace` during orderly shutdown. If explicit cleanup fails, the
runner aborts; the kernel then removes mappings owned by the exiting runner
thread. This lifecycle cleanup does not broaden the supported driver ABI or
prove device behavior safe at runtime.

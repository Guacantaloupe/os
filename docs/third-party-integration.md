# Third-party OS integrations

This file tracks integration into this OS, not whether an upstream project is
complete. A component counts as integrated only when its pinned source builds
for a supported target, its OS adapter is connected to real kernel/user
services, and a functional boot/runtime path has been verified. The Windows
and Linux compatibility roadmap, package relationships, and current repository
inventory are tracked in [the compatibility stack plan](windows-compatibility-stack.md).
PowerShell x86-64 and AArch64 builds compile and link the kernel, ACPICA,
libfdt, FatFs, and user images; they also produce lwIP and lwext4 freestanding
archives and pass them as link inputs. Both boot paths reference the lwext4
mount adapter and link a scheduler-backed lwIP
`tcpip`/socket configuration. The x86-64 QEMU runs documented below provide
runtime evidence for selected boot paths, not full hardware or API coverage.
An AArch64 QEMU `virt` boot now also reaches M11: Limine loads the generated
QEMU device tree, libfdt validates it, GICv2 and the EL1 timer initialize, and
the kernel mounts its RAM FAT12 and ext2-compatible volumes and byte-verifies
`/README.TXT` and `/ext/README.TXT` through the VFS. Both architectures also
create, write, sync, read back, and unlink a file through the lwext4 VFS. The
ext volume is writable but RAM-backed and volatile, not physical storage.
The x86-64 AHCI/GPT boot path now recognizes one private OS data partition type
(`a9d5c020-317c-4d7a-9000-4f5344415441`) and can mount that unique partition as
ext4 `/data` when the parent block service exposes write and flush callbacks
and the filesystem advertises an ext4 journal. A missing journal or failed
recovery refuses the writable mount, so settings fall back to volatile storage.
Every other GPT child remains read-only; missing or duplicate matching GUIDs
leave all children read-only, and the OS never formats a partition. Settings
and screenshot writes prefer `/data/system` and fall back to volatile
`/ext/system`. A GPT AHCI disk is booted in QEMU for the `/usr` runtime test, which verifies partition discovery and a read-only ext4 mount;
the writable `/data` path's write/flush/reboot readback and physical disks
remain unverified. AArch64 now stages an isolated
Ring 3 NVMe block service and mounts only the same unique GPT data GUID at
`/data` after read/write/flush, journal recovery, and GPT checks. Run
`scripts/run-aarch64-persistent-data-qemu.ps1` to attach a QEMU NVMe device;
on first run, it creates a 128 MiB ext4 seed inside a GPT image at
`build/aarch64/os-data-nvme.img`. Later runs reuse that image without
modifying or reformatting it. Pass `-DataDisk <path>` to select another raw
disk, or `-SizeMiB <2..1024>` to size the initial ext4 partition. Invalid,
missing, or duplicate GUIDs still leave `/data` unavailable. The script and
driver path have not yet been run in QEMU or against physical NVMe hardware;
write/flush/reboot readback remains an acceptance gap.
A unique root-bus `arm,smmu-v3` register window of at least 128 KiB is reported
during AArch64 boot diagnostics. The FDT description authorizes the device
window only after the PMM confirms that it overlaps neither usable RAM, ACPI,
modules, the kernel, the framebuffer, nor mapped-reserved memory; the window is
then protected from user MMIO capabilities. This accepts device MMIO in
Limine `RESERVED` ranges or unmapped physical holes, as QEMU `virt` describes
its SMMU at `0x09050000`. At boot, if CR0/CR0ACK and GBPA are idle, the kernel
sets GBPA.ABORT with a bounded UPDATE handshake, confirms the readback, and
leaves CR0.SMMUEN clear. This denies non-secure transactions in global bypass.
A fresh AArch64 QEMU boot on 2026-11-30 read IDR0=`0xd44101b`,
IDR1=`0x2730010`, SID width 16 and OAS 44; the GBPA update succeeded
(`global-abort=1`, GBPA=`0x101000`). The current startup code now attempts to
prepare a 256-entry command queue and a two-level stream table for supported
16- or 17-bit SIDs, issues `CFGI_ALL` plus `CMD_SYNC`, and keeps SMMUEN clear.
The kernel now also maps the full SMMU register window and, after GIC and
scheduler startup, attempts to allocate a 128-entry event queue and install
exclusive event/global-error IRQ handlers when the firmware supplies valid
routes. It enables EVTQ and error reporting while keeping SMMUEN clear. The
handlers retain a bounded last-event record and error counters; event overflow
or a global error disables the SMMU control and interrupt enables, leaving
GBPA.ABORT as the DMA guard. The command queue, stream-table, and new fault
reporting paths compiled and linked on 2026-11-30 but have not been run in
QEMU; the earlier QEMU log predates these changes. DMA remains disabled. The
capability validator, DMA syscalls, manifest parser, and ABI feature mask
independently keep user DMA authority disabled. The translation-domain
candidate check also requires a recognized IDR5 OAS encoding, supported
stage-1/stream-table formats, no firmware-preset tables/queues, and no relaxed
ordering. No stream entry or translation domain is attached, and bus-master
DMA drivers remain disabled.
AArch64 also resolves named SMMUv3 GIC routes (combined or
eventq/gerror/priq/cmdq-sync) with strict SPI and trigger validation for
diagnostics; QEMU boot discovered eventq/gerror/priq/cmdq-sync routes. The new
fault-reporting setup has not yet been runtime-verified. The AArch64 kernel
discovers a unique generic PCI ECAM host from the DTB, accepts its described
window only when the PMM confirms no overlap with non-device memory, protects
it from user MMIO capabilities, and quiesces every present function's bus
mastering, INTx/MSI/MSI-X, ATS, PRI, and PASID before exposing serialized,
read-only configuration reads to ACPICA. The same QEMU boot quiesced two
functions and reported generic read-only ECAM ready. A failed or unsupported
quiesce leaves PCI access unavailable. The FDT layer can translate
a PCI requester ID through a bounded,
non-overlapping `iommu-map` to a one-cell `arm,smmu-v3` stream ID; it rejects
missing maps, multiple providers, and overlapping requester or stream ranges.
Driver-facing PCI writes/enumeration and SMMUv3 translation domains remain
absent, so DMA stays disabled. The SMMUv3 probe, PCI ECAM quiesce, FDT routing,
and named-IRQ discovery have QEMU startup evidence from a 512 MiB, one-CPU
`virt` boot that continued into the EL0/Wayland desktop. The newer command
queue/stream-table preparation and event-reporting code are compile/link-only;
they still need QEMU startup acceptance before being treated as working
runtime paths. No physical-hardware validation or DMA isolation-domain
evidence exists.
A two-worker lwext4 file-operation check passes on AArch64 QEMU; that machine
has one CPU, so it verifies thread interleaving rather than parallel CPU
execution.
The AArch64 Linux raw-syscall smoke additionally opens `/README.TXT`, verifies
`read`, `lseek(SEEK_CUR)`, `lseek(SEEK_SET)`, and a reread, then creates a file
on `/ext`, writes and syncs it, reopens and byte-compares it, and unlinks it.
The AArch64 Linux personality now accounts anonymous `mmap` pages per process
and shares a 512 MiB budget with `brk`, returning the pages to the budget on
`munmap` and refusing heap growth that would exceed it. AArch64 maps these
contiguous virtual ranges over noncontiguous physical frames; the QEMU smoke
checks anonymous mmap/unmap with a 1 MiB region before continuing through the
filesystem and `/dev/null` checks. The AArch64 syscall
implementation now accepts `MAP_SHARED | MAP_ANONYMOUS` for threads sharing an
address space with `CLONE_VM`; the x86-64 and AArch64 builds pass for this
addition, but no AArch64 runtime acceptance covers it yet. AArch64 `msync`
validates its flags and that the requested pages belong to tracked mappings;
it has no writeback action for eager anonymous mappings or private file
snapshots. This also has build-only evidence. File-backed shared mappings
still require a shared page cache and writeback path. A per-process mapping
lock and busy lease now serialize `mmap`, `munmap`, `mprotect`, `msync`, and
`brk` accounting without holding a spinlock across frame allocation or VFS
snapshot I/O; competing mapping syscalls return `EAGAIN`, while a busy `brk`
request preserves Linux's current-break return value. This hardening is
build-only and has no runtime contention check. An earlier QEMU run
hit an EL1 data abort in `aarch64_restore_frame` during PL031 activity. New
AArch64 user threads now set SP_EL1 to their own kernel-stack top before first
entry to EL0; a subsequent 120-second QEMU run reached M11 and the private
file-mmap PASS marker without reproducing that exception. A separate PL031 IRQ
storm was traced to incorrect PrimeCell register offsets in the driver: it
cleared a reserved register instead of ICR. The driver now uses the PL031 CR,
IMSC, RIS/MIS, and ICR offsets; a 60-second QEMU run showed the RTC advancing
once per second without watchdog quarantine or an EL1 panic.
The AArch64 context switch now saves and restores the interrupted EL0 stack
pointer across timer preemption and blocking syscalls. QEMU runs the static
AArch64 mlibc startup smoke through `main()`, validates `argc`/`argv` and the
initial TLS value, and records its PASS output; the combined boot smoke ran for
25 seconds without reproducing the earlier EL1 exception.
The AArch64 boot image now packages the shared mlibc `ld.so` and `libc.so` as
immutable Limine modules and exposes them through the read-only `/lib` VFS.
QEMU confirms this mount during boot. AArch64 Linux `MAP_PRIVATE` file-backed
`mmap` now copies a bounded VFS file snapshot into owned user pages, preserves
the descriptor position, and retains W^X and the per-process page budget; the
static mlibc QEMU smoke maps `/lib/libc.so`, checks its ELF header, and verifies
that the fd position is unchanged. AArch64 ET_DYN applications with the exact
`/lib/ld.so` interpreter are now loaded with separate PIE/interpreter biases,
ELF permissions, and Linux auxv entries. The mlibc AArch64 loader now derives
its own load bias from `__ehdr_start` because this lld build leaves AArch64
GOT[0] unset. Its DSO mapping path also needs `MAP_FIXED`; the AArch64 Linux
personality now permits fixed mappings only when replacing ranges already
tracked as that process's mmap reservation, and rejects attempts to replace
kernel-managed ELF or stack mappings. QEMU reaches the dynamic program's
`main()` and validates its initial TLS value. AArch64 context switches save
and restore `TPIDR_EL0`, so one process's mlibc thread pointer cannot leak
into another process on the same CPU. QEMU reaches both static and dynamic
mlibc `main()` functions, validates TLS, and continues without the earlier
cross-address-space EL0 fault. AArch64 Linux `clone` now supports the shared
thread flags used by mlibc, per-thread TLS, child TID publication/clear, and
the private futex `WAIT`/`WAKE` operations used by thread startup and join.
The x86-64 and AArch64 syscall branches now share the same futex queue and
wake-selection path, including `WAIT_BITSET`/`WAKE_BITSET` masks and waiter
removal on timeout or thread exit. The bitset operations have compile evidence
only; no QEMU or physical-runtime acceptance has been run for this extension.
`mprotect` accepts page subranges inside tracked mmap reservations for guarded
thread stacks. QEMU's dynamic mlibc smoke creates and joins a pthread, verifies
separate thread-local storage, and reports PASS. Process creation/fork,
process-shared futexes, signals, and broad application compatibility remain
incomplete.
The isolated AArch64 PL031 manifest driver now loads, maps its
authorized MMIO window, binds its GIC interrupt and receives RTC events. QEMU's
single-CPU GICv2 implements the CPU target registers as read-as-zero/write-ignored,
so the boot path uses the only CPU as the implicit target in that configuration.
AArch64 driver restart requests recheck and claim the per-driver `launching`
state under the scheduler lock, preventing concurrent supervisor requests from
creating duplicate instances of one driver.

The Limine config generator now collapses repeated module tags when the same tag points to the same boot file and rejects ambiguous duplicate tags; this prevents `boot_module_find` from treating repeated framebuffer demos as ambiguous after repeated builds. The x86-64 QEMU `q35` boot was rerun with one and four virtual CPUs. Both runs
reached M10. Serial output confirmed ACPICA table/namespace initialization,
FatFs FAT12 and writable RAM-backed lwext4 mounts, lwIP core and loopback-service
startup, Linux x86-64 syscall smoke (`PASS`), user-mode UART IRQ handling plus
supervisor restart, and four-CPU scheduler activity. With the e1000e attached
behind a PCIe root port whose ACS checks pass, the scoped VT-d unit started, the NIC sent and received
frames, and QEMU user networking supplied DHCP lease `10.0.2.15`. A separate
AHCI smoke run adds a second controller behind a QEMU PCIe root port; an
isolated ring-3 manifest driver receives BAR and IOMMU DMA capabilities, reads
one sector, verifies the ext2 superblock magic, disables bus mastering, and
revokes its DMA, CPU-memory, and MMIO mappings on success or driver-reported
failure. The latest run (`build/qemu-x86-ahci-dma-revoke-idempotent.log`) also
checks that the old IOVA cannot be unmapped again and that the revoked
MemoryObject capability cannot create another DMA mapping. This verifies one
emulated AHCI DMA diagnostic path only. These runs do not verify physical hardware, USB
enumeration, graphics, or application suites. The current AHCI source now also
contains an ATA IDENTIFY/LBA48 endpoint block service for read/write/flush;
that service only has compile evidence, is not mounted into VFS, and has not
been exercised in QEMU. It requests a 32-bit IOVA and keeps a 2 MiB CPU mapping
with the command page and request buffers inside its device IOVA domain. Its PCI
identity and BAR validation now goes through the shared user-driver PCI helper;
the helper also exposes bounded conventional and extended capability walkers
over read-only config access scoped to the assigned Device capability.
The AHCI and opt-in NVMe probes now share `kernel/user/driver_mmio.h` for
page-aligned, overflow-checked MMIO mapping and explicit unmap lifetime state;
this is a reusable syscall wrapper, not evidence of a general production
storage service.
The dedicated `scripts/run-ahci-dma-fault-qemu.ps1` build injects a write to an
unmapped IOVA only in the QEMU diagnostic image, after the authorized sector
read succeeds. QEMU reports the requester SID, blocked address `0x10000000`,
and VT-d fault reason; the watchdog quarantines the requester and terminates
the owning driver group. The runner restores the ordinary non-fault-injection
boot image in `finally`. This verifies the emulated VT-d fault response, not
behavior on physical controllers.

The x86-64 boot path now uses a bounded static ELF64 `ET_EXEC` loader for the
root and supervisor images. It validates load ranges, maps read-only/executable
segments separately from writable/NX segments, rejects W+X and overlapping
pages, and creates a 16-byte-aligned SysV entry stack with `argc=1`, a module
name in `argv[0]`/`AT_EXECFN`, empty `envp`, and `AT_PAGESZ`/`AT_ENTRY` auxiliary
entries. The loader exposes the program-header table through `AT_PHDR`,
`AT_PHENT`, and `AT_PHNUM`; if the table is outside a load segment, it maps a
read-only copy above the image and reserves that page from `brk`. It places
16 bytes from the initialized kernel ChaCha20 DRBG at `AT_RANDOM`. The DRBG
seed mixes up to eight Limine entropy values with x86 RDSEED/RDRAND or
AArch64 RNDR samples when available; Limine values are best-effort and do not
guarantee hardware-grade entropy. Boot is refused if every seed source is
unavailable. The loader accepts
relocation-only x86-64 `ET_DYN` static PIE images at a fixed load bias and
applies symbol-free `R_X86_64_RELATIVE` RELA entries only to writable, NX
`PT_LOAD` ranges. A new opt-in boot path accepts a bounded absolute `PT_INTERP`
path, reads the interpreter from VFS, maps its ET_DYN load segments into the
same address space, and starts at its entry with `AT_BASE` and the main image's
`AT_ENTRY`; the interpreter performs its own relocation and dependency loading.
Static-image PT_TLS, W+X segments, malformed paths, and overlapping mappings
are rejected. For dynamically linked images, the loader validates and passes
PT_TLS metadata through to the interpreter; TLS allocation and initial TLS
runtime behavior remain unverified.
This dynamic path has compile/link evidence only; interpreter startup,
shared-object loading, and dynamic TLS remain unverified. x86-64 manifest
drivers and AArch64 manifest drivers now
use bounded ELF64 `ET_EXEC` segment loaders rather than flat blobs. Both
validate the manifest entry, enforce W^X for loaded segments, and use
zero-filled pages for writable data and BSS. The AArch64 linker aligns its
load segments to page boundaries to keep their permission mappings separate.
Both manifest launchers wrap driver page tables in managed address-space
objects, allowing a driver to request its own address-space capability for
shared user-thread creation.
The x86-64 QEMU run started the UART manifest driver and restarted it after
exit; the AHCI DMA manifest did not launch because no supported isolated VT-d
domain was available. AArch64 QEMU now accepts and starts the isolated PL031 manifest driver; it maps only the DTB-authorized non-DMA RTC window and services repeated RTC IRQs. Other AArch64 manifest devices and dynamic driver images remain unverified. The AArch64 driver loader currently accepts
only static `ET_EXEC`, not PIE or dynamically linked images.

Opt-in x86-64 and AArch64 Linux syscall personalities are available for isolated
user threads. Blocked standard signals support per-thread `rt_sigprocmask`,
same-task `kill`/`tgkill`, and `signalfd4` with `poll` and 128-byte `read`
records. Standard signals coalesce; `SIGKILL` and `SIGSTOP` cannot be blocked.
The 2026-12-05 update applies default termination for self-targeted, unblocked
`SIGKILL`, `SIGINT`, `SIGABRT`, and `SIGTERM`, recording `128 + signal` as the
thread-group exit status. The new fatal-action path has x86-64 and AArch64
kernel-object compile evidence only; no runtime signal-termination acceptance
has been run. Cross-process delivery, `rt_sigaction` handlers, real-time signal
queues, job control, and `ppoll` temporary masks remain unsupported.

The ABI also implements `read`, `write`, `pread64`/`pwrite64` (bounded to 64 KiB,
with the shared open-file offset restored after each call), `readv`/`writev` (up to 32 vectors and
64 KiB total per call), `open`/`openat` (including directory
descriptors), `getdents64`, `close`, `close_range` (close or mark `CLOEXEC` on
the bounded fd table; `CLOSE_RANGE_UNSHARE` returns `EOPNOTSUPP`),
`dup`/`dup2`/`dup3` for managed VFS,
socket, event, and epoll descriptors. `dup2`/`dup3` can redirect a managed
descriptor onto standard fd 0-2; `dup3(O_CLOEXEC)` is available on both ISAs.
Built-in serial streams themselves cannot yet be duplicated to another fd.
`close_range` and the fd 0-2 redirection path have compile evidence only and
no runtime acceptance.
Linux ABI processes also expose the OS-specific endpoint and MemoryObject IPC
operations in `kernel/include/abi/linux_ipc.h`: create a private endpoint,
send/receive or try-receive a message, make a synchronous call, reply, create a
MemoryObject from an authorized broker, map/unmap it at the reserved snapshot
address, and revoke local capability rights. These calls are outside the
upstream Linux syscall table and require capabilities already held by the
process; the kernel provides no global service lookup. Message pointers,
reserved fields, map rights, and transferred-capability flags are checked
before dispatch. The persistent Wayland compositor now uses this ABI to return
read-only Desktop Session catalog snapshots and process window
activate/close/launch requests from a trusted Welcome client. Welcome validates
catalog generations and entry indices, then asks a separately capability-gated
App Manager to launch an application. A shared boot catalog currently contains
Linux/Wayland Welcome and OS-native Hello entries, and the Welcome Launch
control can select either. The App Manager launches only those boot-registered
images: Welcome receives VFS read and Wayland `CONNECT`, while Hello receives
no additional capability; neither receives Desktop Session, display, raw-input,
or relaunch authority. MemoryObject snapshots are moved to the receiver, which
drops `GRANT` before mapping them read-only. The catalog is static and boot
image-backed, not a general package installer: manifests, signed installation,
and app-instance to-window association use the trusted launch PID instead of the client-supplied `xdg_toplevel.app_id`: the kernel records AF_UNIX peer credentials at connect/socketpair time, Wayland reads them through `wl_client_get_credentials`, and the compositor resolves a live PID through its App Manager endpoint. This association is metadata only and grants no authority. Package manifests and signed installation remain future work. x86-64 and AArch64
QEMU launch-smoke runs both verified the two catalog entries and their separate
Linux and OS-native launch paths. The AArch64 ELF loader now separates the user-process argc/argv stack from Linux-only PIE, TLS, and brk policy; OS-native Hello uses the process stack without enabling the Linux personality.

The App Manager now retains each launched instance's boot-catalog entry ID and exposes it through `LOOKUP_INSTANCE_APP`, keyed by the kernel-reported AF_UNIX peer PID. The compositor resolves that ID against the immutable catalog and uses the registered application name in the Dock and task switcher; client-provided `app_id` remains display metadata and does not establish application identity. Desktop application snapshots now copy the catalog capability flags into the record's descriptive `flags` field so OS settings can present declared permissions; the flags do not grant authority. The full x86-64 and AArch64 builds pass with these paths; runtime identity and permission-display behavior have not yet been verified.

The persistent compositor's OS Dock now draws an `APPS` menu from the same fixed catalog and calls the App Manager endpoint directly when a row is clicked. In the desktop session, `Super+Space` or `Alt+Space` toggles the menu, Up/Down moves selection, Enter launches, and Escape closes it. Both `-AppLaunchOnly` QEMU profiles now derive menu geometry and catalog-count assertions from the shared built-in app catalog. On 2026-12-02, x86-64 passed mouse and keyboard launch of Hello OS, keyboard dismissal, and the three-entry catalog check; AArch64 passed the same catalog and launch smoke with `Alt+Space`, ANSI Down, Enter, and Escape through PL011. This validates serial escape-sequence parsing and compositor event routing, not a physical keyboard/HID backend; normal desktop input now has an opt-in VirtIO-input relative-pointer backend for QEMU (see [VirtIO-input pointer backend](virtio-input-pointer.md)), while a physical hardware pointer backend still lacks verified support.
`fcntl` (`F_GETFD`, `F_SETFD`, `F_GETFL`, `F_SETFL` for `O_APPEND`,
`F_DUPFD`, `F_DUPFD_CLOEXEC`),
`lseek` (`SEEK_SET`, `SEEK_CUR`, and `SEEK_END` for regular files),
`fchdir` for open directory descriptors,
`access`/`faccessat`, `stat`, `fstat`, `newfstatat`, and a `statx` subset for
VFS paths and `AT_EMPTY_PATH` descriptors (basic mode, identity, size and
block fields; timestamps and mount/device metadata are not reported),
`mkdir`/`mkdirat`, `unlink`/`unlinkat`, `rmdir`,
`rename`/`renameat`, `fsync`, `fdatasync`, `truncate`, and `ftruncate` over the kernel VFS,
with descriptors 3-31, descriptor tables, cwd, mmap accounting, and `brk`
stored in a reference-counted Linux process-state object; nonblocking Linux
syscalls serialize on its process lock while sleep/yield/futex-wait paths stay
unlocked; blocking VFS `read`/`write` pin the open file description while the
process lock is released, so a sibling `close` cannot free the VFS handle
during I/O. Paths support absolute names plus
normalized paths relative to `AT_FDCWD` (with per-process `chdir`/`getcwd`,
initially the VFS root) or an open directory descriptor,
and 64 KiB maximum per transfer. Symbolic links are not
implemented. Duplicated VFS descriptors share the
same open object, offset, and append state; stdio descriptor duplication is not
implemented. Linux VFS syscalls now serialize through one scheduler-backed,
sleepable lock, so backend I/O may wait for a user-mode block service without
holding an IRQ-disabling spinlock. Waiters use per-thread queue nodes and are
removed on thread exit; descriptor references are pinned before dropping the
process lock for backend work. VFS file/directory reference counts use
atomic retain/release, and Linux descriptor acquisition plus AArch64 directory
`fstat`, `fchdir`, and file-backed mmap snapshots pin their objects under the
process lock before running backend work; both architecture builds pass for
these changes. AArch64 `execve` now detaches `FD_CLOEXEC` objects under the
process lock and closes them after releasing it. The lock is coarse, so
unrelated Linux VFS operations serialize. If a thread exits while it owns the
lock, the lock is poisoned because an interrupted backend operation cannot be
rolled back safely; Linux process groups that next try to acquire the lock are
terminated, containing the failure without panicking the kernel. The shared
Linux VFS service remains unavailable after poisoning, and this owner-exit path
has compile evidence for x86-64 and AArch64 but no QEMU runtime verification
yet. lwext4 also keeps its lock poisoned after an interrupted owner; a later
thread attempting to enter the damaged ext4 backend exits at the thread
boundary instead of panicking the kernel. The mount remains unavailable and
this containment path is compile-only. `execve` loads a VFS ELF image with bounded argv/envp, terminates
sibling threads after unlinking their lwIP semaphore/mutex/mailbox wait nodes,
preserves cwd and non-`FD_CLOEXEC` descriptors, and resets the process heap and
mappings. The waiter cleanup and mutex ownership handoff compile for x86-64 and
AArch64; both architectures now compile VFS-backed `execve` paths with bounded
`argv`/`envp`, executable-bit checks, close-on-exec descriptor handling, and
ELF replacement. AArch64 computes a 16 MiB `brk` range after the loaded image,
keeps it clear of the interpreter and mmap arenas, and switches the saved EL0
return frame to the new image. x86-64 QEMU now verifies `execve` replacing the
running image and passing `argv[1]` plus `envp[0]` (`Linux execve argv/envp:
PASS`). AArch64 QEMU also verifies image replacement and checks `argc`,
`argv[1]`, and `envp[0]` (`AArch64 Linux execve argv/envp: PASS`). Dynamic-
interpreter execution after `execve` and failure-path coverage remain
unverified.
The AArch64 syscall personality now also implements VFS `pread64`/`pwrite64`
(up to 64 KiB), restoring the descriptor's shared open-file offset after each
call and preserving `O_APPEND` state around explicit-offset writes; these new
paths have build evidence only and no dedicated runtime coverage yet.
AArch64 also now implements VFS `truncate` and `ftruncate` using explicit
per-process write authority; the descriptor form pins the open file handle,
and the path form resolves against the process cwd. Both paths are compile-only
and do not yet have dedicated runtime checks.
AArch64 `fdatasync` is also wired to the VFS data-only sync flag; its separate
syscall path has compile evidence only.
File offsets may seek beyond EOF without extending the file; a later write
zero-fills the gap. lwext4 truncate extension is currently bounded to 16 MiB
per operation. This Linux personality reports UID/GID 0; access to file data
is still constrained by per-task VFS rights, and execute checks require an
execute bit. Multi-user credentials and ownership changes are not implemented.
`O_RDONLY | O_CREAT` is supported while still requiring the task's
explicit VFS write right for the namespace mutation; the resulting descriptor
remains read-only. Linux `brk` grows a zeroed, per-process heap below the initial user
stack, capped at 16 MiB. `unlinkat` supports only the `AT_REMOVEDIR` flag;
permission modes are not implemented. VFS access defaults to denied; kernel
policy must grant read/write rights before a task starts. The VFS contract now carries inode
numbers and mode bits; the FatFs backend still synthesizes them, while the lwext4 path bridge
reports the on-disk inode and mode. VFS does not yet carry timestamps, so Linux stat timestamps
remain zero.

The block-device registry now serializes registration and lookup across CPUs.
Published device descriptors remain immutable and address-stable, allowing
late device discovery without invalidating filesystem references. Unregister
and hot unplug remain unsupported until filesystems can drain outstanding I/O
and release their device references. The kernel IPC endpoint API now also has
a bounded object-based RPC path: a timeout unlinks an unpaired request or
detaches a pending reply, while a server-thread exit fails a paired caller. lwext4's
global filesystem lock is scheduler-backed and sleepable so a future user-mode
block driver can service requests without a spinlock held. The opt-in x86-64
NVMe driver registers its private endpoint as a live block service. Each
bounded read/write/flush uses a temporary capability-backed MemoryObject over
the RPC and copies through a pre-mapped, device-scoped DMA staging area capped
at 1 MiB; the device cannot DMA into arbitrary kernel buffers. QEMU verifies
Identify, ext2-superblock read, and the mounted-volume read/write/sync/unlink
path (`storage: live NVMe lwext4 read/write/sync/unlink PASS`), plus a 16 KiB
write/flush/readback through a four-page PRP list in unallocated blocks of the
disposable image (`storage: NVMe multi-page PRP block I/O PASS`) and a
1 MiB maximum block read/write request split according to Identify
Controller's MDTS limit (512 KiB per command on this QEMU controller). It
checks the ext2 superblock and tail data, then writes the identical 1 MiB
snapshot back and byte-compares the readback
(`storage: NVMe 1 MiB block request MDTS-split read/write PASS`). The driver uses separate
private endpoints for IRQ events and block requests, a nonblocking endpoint
receive syscall, MDTS-aware command chunking, and bounded multi-page PRP lists.
This is opt-in
x86-64 QEMU coverage, not a production storage driver: error recovery after a
controller timeout, reset, device unregister, hot unplug, physical hardware,
and SPDK integration remain unsupported.
Standard output/error remain bounded serial streams. Descriptor cleanup runs
when dead threads are reaped. Linux `set_tid_address` records a clear-child-TID
word; normal thread exit in its active address space clears it and wakes one
matching private-futex waiter. An external cross-address-space supervisor
kill cannot safely write that user pointer and skips the clear. The personality
also implements `uname`, `sysinfo` (usable-RAM page counts and live user process-group
count), query-only `getrlimit`/`prlimit64`, `getpid`, `gettid`, `getrandom`
(SHA-256-mixed, entropy-seeded ChaCha20 DRBG, up to 4 KiB per call), `sched_yield`,
and Linux `sched_getaffinity`/`sched_setaffinity` on x86-64 and AArch64. Thread
affinity masks are inherited by Linux clones and filter scheduler dispatch;
the current kernel supports at most eight online CPUs. The affinity path has
both-architecture build evidence, but no runtime acceptance yet.
It also implements `clock_gettime`, `clock_getres`, relative `nanosleep`,
`exit`, and `exit_group`;
`clock_nanosleep` accepts `CLOCK_REALTIME`, monotonic, and monotonic-coarse
clocks with relative or absolute deadlines. Relative realtime sleeps are exercised
through the mlibc `nanosleep()` path on both ISAs; monotonic clock resolution
and sleep granularity are one 100 Hz timer tick.
`arch_prctl(ARCH_SET_FS/ARCH_GET_FS)` manages a per-thread user TLS base and
the kernel restores it during scheduling and before initial ring-3 entry. This
does not implement dynamic ELF TLS module loading.
`prctl` implements the bounded options `PR_SET_NAME`/`PR_GET_NAME`,
`PR_SET_DUMPABLE`/`PR_GET_DUMPABLE`, `PR_SET_NO_NEW_PRIVS`/
`PR_GET_NO_NEW_PRIVS`, and `PR_GET_SECCOMP`; the process comm and prctl state
are inherited by Linux clones, and `PR_SET_NAME` is kept separate from the
kernel's internal thread role name. Unsupported options return `EINVAL`.
The x86-64 raw-syscall smoke exercises these options; the AArch64 raw-syscall
smoke covers the same PR_SET/GET_NAME, dumpable, no-new-privs, seccomp, and
invalid-option cases and prints `AArch64 Linux prctl compatibility: PASS` in
two QEMU runs.
Linux x86-64 and AArch64 also implement `getcpu`, `set_robust_list`, and
`get_robust_list`. `getcpu` returns the current per-CPU index and NUMA node 0.
`set_robust_list` accepts only a 24-byte `robust_list_head` and stores the
registration per thread; `get_robust_list` supports pid 0, the calling thread's
TID, or another thread in the same thread group and returns the registered head
and length (zero/zero when unregistered). Other thread groups and unknown PIDs
return `ESRCH`, and exec resets the registration. At self-exit the kernel walks the
registered 24-byte head, bounded to 2048 nodes, also handles `list_op_pending`,
atomically clears the owner TID and sets `FUTEX_OWNER_DIED` while preserving
`FUTEX_WAITERS`, and wakes one waiter through the existing private-futex queue.
External supervisor kills cannot access the target address space and skip
user-memory cleanup; PI robust futexes (low-bit list encoding) and queries for
another thread group remain unsupported. The x86-64 raw smoke registers one
linked list node plus a `list_op_pending` node in a clone child, queries the
child's head/length through same-group `get_robust_list`, then waits with
`FUTEX_WAIT_PRIVATE` while the child exits; it verifies both owner-died words and
child-TID clearing. It prints
`Linux x86-64 getcpu and robust-list compatibility: PASS` and
`Linux x86-64 robust-list exit cleanup: PASS` in two QEMU boots. The AArch64 raw
smoke uses syscall numbers 168/99/100 and prints
`AArch64 Linux getcpu and robust-list compatibility: PASS`. After that
registration contract it creates a raw-clone child thread with the required
VM|FS|FILES|SIGHAND|THREAD flags; the child obtains its TID and registers a
24-byte head containing two linked nodes plus a third unlinked
`list_op_pending` node, with all three futex words holding its TID. After
setting a ready flag, the parent reads the node TID, sets a parent-waiting flag
and blocks in `FUTEX_WAIT_PRIVATE` on that node's futex with a 2-second timeout;
the child waits for the flag, sleeps 500ms and exits. The parent then verifies
for all three nodes that `FUTEX_OWNER_DIED` is set and the TID field is cleared,
and prints `AArch64 Linux robust-list exit cleanup: PASS`,
`AArch64 Linux robust-list pending/multi-node: PASS` and
`AArch64 Linux robust-list wake delivery: PASS`. Two tracked QEMU boots with the
standard `virt,gic-version=2,iommu=smmuv3` machine and matching DTB reach M11
and also pass the existing mmap/FatFs/lwext4/Null.sys, prctl, execve and PL031
markers. The AArch64 path now covers mark/TID-clear for two linked nodes and a
pending node plus a waiter woken through the robust-exit path; same-group
cross-thread queries remain x86-64-only runtime evidence, and PI/shared futexes
and external-supervisor kills remain unsupported.
`clone` now accepts the restricted x86-64 pthread flag set used by mlibc
(`CLONE_VM|FS|FILES|SIGHAND|THREAD`, optional `SYSVSEM`, `SETTLS`, and TID
options). It gives the child the prepared user stack and restores the saved
post-syscall register context with `RAX=0`; Linux `exit` retires only the
calling thread, while `exit_group` terminates the whole process group. TID
publication copies under the already-held scheduler lock without recursively
acquiring it, and the child remains blocked until its TID state is initialized.
The dynamically linked mlibc QEMU sample now creates and joins a pthread and
verifies distinct per-thread TLS values. Fork, separate address spaces, signal
delivery/actions, and cross-process shared mappings remain unsupported.
`rt_sigprocmask` stores the per-thread 64-bit mask and clone inherits it; this
does not deliver or handle signals.
Linux `poll` and `ppoll` support up to 128 descriptors per call, wait on lwIP
sockets, and report requested read/write readiness for open VFS files and
directories. `ppoll` currently accepts a null signal mask; signal-mask changes
and delivery are not implemented. The dynamic mlibc QEMU smoke verifies an
empty zero-timeout poll and readable readiness after a TCP loopback response;
close-race and larger descriptor-set behavior remain unverified.
Linux `epoll_create1`, `epoll_ctl` (ADD/MOD/DEL), and `epoll_wait`/`epoll_pwait`
support up to 32 watches for socket, eventfd, and timerfd descriptors, including
`EPOLLET` and `EPOLLONESHOT`. The Wayland compositor startup smoke passed on
x86-64 and AArch64 QEMU: it checks duplicate-edge suppression, a new eventfd
edge after read-then-write without an intervening wait, retention of an eventfd
edge that is drained before the next wait, one-shot disable, and `MOD` rearm. It
also verifies that an AF_UNIX socketpair read edge survives a write followed by
an immediate read before `epoll_wait`; it likewise verifies a queued signalfd
signal drained before `epoll_wait`. It also verifies an lwIP UDP loopback read
edge after the datagram is drained before `epoll_wait`. Readiness generations
retain eventfd and timerfd transitions; local socket generations cover AF_UNIX
stream read, write, connect, accept, and peer-close changes; lwIP socket
generations cover callback-reported read, write, and error transitions; and a
newly queued signal matching a signalfd mask advances its read generation.
The 2026-12-03 follow-up now advances a signalfd readiness generation when a
mask change newly blocks an already-pending matching signal, and accounts for
an already-readable signalfd when a watch is added or modified. A focused smoke
was added for unblocking and reblocking a pending signal after its first edge.
The x86-64 and AArch64 full builds passed on 2026-12-03, including 34 and 27
verified Limine paths. The same day, x86-64 `-WaylandOnly` and AArch64
`-RequirePointer` QEMU acceptance both passed with the new smoke that drains an
edge, unblocks and reblocks a pending signal, and requires the mask-change edge
without a duplicate after draining it. This validates the configured
single-threaded signalfd path; process-wide signal delivery, regular-file
watches, and broader concurrent close/rearm behavior remain unsupported or
unverified.
The x86-64 `pselect6` path translates Linux fd sets through the same readiness
core; AArch64 has the matching fd-set conversion and readiness path. Both accept
only a null signal mask and support the 1024-descriptor Linux fd-set limit;
readiness counts returned set bits across the three sets. Timeout and readiness
behavior have build evidence but no runtime acceptance yet.
The Linux x86-64 socket descriptor bridge now connects `socket` (IPv4 stream
and datagram), `bind`, `connect`, `listen`, `accept`/`accept4`, `shutdown`,
`sendto`/`recvfrom`, a bounded `sendmsg`/`recvmsg` path (up to 32 vectors and
64 KiB, without ancillary data or message flags), `getsockname`/`getpeername`,
`getsockopt`/`setsockopt` (up to 128-byte option values), and socket
`read`/`write` to lwIP. It supports descriptor duplication, close-on-exec
bookkeeping, and lwIP nonblocking mode through `fcntl`; `SOCK_RAW` is excluded.
The shared `sendmsg`/`recvmsg` path converts IPv4 message-name addresses at
the Linux/lwIP ABI boundary and copies at most one `sockaddr_in`; IPv6 and
non-IPv4 message names are rejected. The existing loopback runtime smoke does
not exercise message-name conversion.
The lwIP API sources required for sockets are included in the archive, and
socket teardown uses an intrusive deferred-close queue so blocking lwIP cleanup
does not run under the descriptor-table spinlock.
The x86-64 QEMU runner attaches an e1000 to QEMU user-mode networking. Runtime
logs verify transmitted and received frames and a DHCP lease (`10.0.2.15`); the
socket application smoke still uses loopback, so outbound DNS and application
traffic to external hosts remain unverified. IPv6 is disabled,
unsupported lwIP socket options and ancillary messages are unavailable, and
the AArch64 socket syscall path has compile evidence only and has not been
exercised by a booted Linux application.
Anonymous and file-backed private `mmap` eagerly copy up to 16 MiB into
private pages; file mappings are snapshots with no shared writeback. The
`MAP_FIXED` can replace a requested subrange contained in one tracked mmap
region, splitting the original region when needed; it refuses to replace ELF
image and stack pages or overlap multiple tracked regions. The Linux
non-fixed address hint is page-rounded down and tried before the process's
next-fit mapping address. The Linux
`MAP_DENYWRITE`, `MAP_EXECUTABLE`, and `MAP_NORESERVE` hints are accepted and
ignored; `MAP_POPULATE` is satisfied by the eager allocation. Other sharing,
locking, and replacement flags remain unsupported. `MAP_SHARED | MAP_ANONYMOUS`
is accepted within the current shared-address-space process model, so threads
created with `CLONE_VM` observe the same pages on x86-64 and AArch64; the
mapping record preserves this flag across x86-64 `mremap(MREMAP_MAYMOVE)`.
Both x86-64 and AArch64 now implement `mremap` for exact tracked mappings:
shrink, in-place anonymous growth, and `MREMAP_MAYMOVE` relocation of anonymous
mappings. Relocation copies through kernel-owned physical backing, including
`PROT_NONE` pages. Eager private file snapshots support shrink only; fixed
relocation, mixed-permission mappings after partial `mprotect`, and
`MREMAP_DONTUNMAP` remain unsupported. Both architectures have build evidence;
neither has dedicated runtime acceptance for these `mremap` paths.
File-backed `MAP_SHARED` is implemented for memfd objects: the VFS exports the
memfd's physical pages and both x86-64 and AArch64 map those pages without
taking ownership, so descriptor transfer followed by `mmap` shares writes
between address spaces. The mapping retains the memfd until exact-range
`munmap`, process teardown, or `exec`; replacing an existing shared region with
`MAP_FIXED` and `mremap` of shared mappings remain unsupported to avoid losing
page ownership or references.
Other file-backed shared mappings still fail because ordinary VFS files do not
have a shared page cache/writeback path. No runtime acceptance exists yet.
On x86-64, `mmap`, `brk`, and `MADV_DONTNEED` reserve a process mapping
change lease while allocating or touching pages; `munmap` and `mprotect` use
the interval-table spinlock and return `EAGAIN` if such a lease is active.
File-backed snapshots retain their VFS file object while reading, so a sibling
thread closing the descriptor cannot free the object during the snapshot.
`mremap` shrink is committed under the interval-table lock, in-place growth
uses the mapping lease, and move operations revalidate the source mapping and
generation before copying or releasing its old pages.
Linux x86-64 `msync` now validates Linux flags and complete tracked-range
coverage; it is a no-op for anonymous mappings and eager private file snapshots
because neither has a shared backing cache or writeback path.
`mremap` supports exact tracked mappings up to 16 MiB. Anonymous mappings
support shrink, in-place growth and `MREMAP_MAYMOVE` copy-and-relocate;
eager private file snapshots support shrink only because growth cannot retain
the original file backing after the descriptor is closed.
`PROT_NONE` permissions are preserved during growth and relocation, including
kernel-side copying of inaccessible owned pages. Mixed-permission mappings
after partial `mprotect`, fixed relocation, and `MREMAP_DONTUNMAP` are
unsupported. `mmap` and `mprotect` support `PROT_NONE` by removing user-mode
page access while retaining the owned backing pages; `mprotect` can restore
access later. `mprotect` within one tracked mapping and exact-region `munmap`
are supported with W^X enforcement. `futex` supports `WAIT` with relative
timeouts, counted `WAKE`, `WAIT_BITSET`, and `WAKE_BITSET`; both unflagged
operations and explicit `PRIVATE` variants use the current address-space key.
`WAIT_BITSET` uses an absolute `CLOCK_MONOTONIC` deadline by default and
supports `FUTEX_CLOCK_REALTIME` for absolute realtime deadlines. Bitset waits
and wakes require a nonzero mask and match waiters when the masks intersect.
Futex words are validated as aligned, readable 32-bit user memory, and a
waiter's bitset is cleared on wake, timeout, or thread exit. Timeouts round up
to the 100 Hz scheduler tick. Cross-process shared futexes remain
unimplemented because process creation and shared file-backed mappings are not
available. PI, requeue, and other futex operations remain unsupported; this
futex slice does not imply that Wine or Proton can run. `madvise` accepts
`MADV_NORMAL`, `MADV_RANDOM`,
`MADV_SEQUENTIAL`, and `MADV_WILLNEED` as no-op hints after validating the
mapped user range on x86-64 and AArch64. `MADV_DONTNEED` clears pages in a
tracked private anonymous mapping subrange; for `MAP_SHARED | MAP_ANONYMOUS`,
it is a no-op so one `CLONE_VM` thread cannot erase bytes visible to its
siblings. File snapshots return `ENOSYS` because their backing is not retained
for reload. Page reclaim and readahead policies are not implemented. Other Linux
syscall numbers return `-ENOSYS`. A static no-libc Linux ABI smoke ELF is
packaged and started by the x86-64 boot flow; QEMU reports
`Linux x86-64 syscall + FatFs/lwext4 + Null.sys contract: PASS`,
`Linux x86-64 prctl compatibility: PASS`, and
`Linux x86-64 getcpu and robust-list compatibility: PASS`, and
`Linux x86-64 robust-list exit cleanup: PASS` for its tested subset.
The smoke task reads the FatFs root file and exercises `openat`, `write`,
`fsync`, `lseek`, `read`, `close`, and `unlinkat` against a temporary file on
the writable ext2-compatible RAM volume. File-operation coverage remains
incomplete. This ABI slice does not provide broad Linux application
compatibility or full mlibc support.

Linux `sched_getaffinity` and `sched_setaffinity` are now implemented on both
architectures. Affinity is stored per thread, inherited by Linux clones, and
enforced when the scheduler selects a runnable thread; masks are restricted to
the currently online CPUs (up to eight). The x86-64 and AArch64 full builds
pass with this path, but it has not yet been runtime-verified.

## Current workspace inventory

| Component | Role | Workspace state | Main missing OS boundary |
|---|---|---|---|
| ACPICA | ACPI tables, namespace, AML and power/device services | Full upstream source pinned at 20260930 / `e85aa3bebaae81ed1e6d163511ac7e1eafe732cf`; all 164 interpreter/runtime C files compile into freestanding archives for x86-64 and AArch64; AArch64 requests Limine's optional RSDP and validates the RSDP checksum, firmware memory range, RSDT/XSDT signature, root length, entry alignment and root checksum, has a bounded checksummed-table lookup helper, and parses validated MADT GICD/GICC records for discovery; the x86-64 archive is connected to its OSL, which implements root pointer, ACPI-memory HHDM mapping, bounded UC mapping for reserved SystemMemory OpRegions, allocation, table overrides, serial diagnostics, port/memory access, MCFG-scoped PCI config reads across validated segments (nonzero-segment writes remain denied until driver/IOMMU isolation), spinlocks, counted semaphores with scheduler-blocked waiters and direct signal wakeup, thread ID, timer, tick-based sleep, PIT-calibrated TSC stall and a bounded (64 item) callback queue with a scheduler-blocked worker woken on enqueue; callback drain waiters are directly woken when the queue and active count both reach zero; deleting a semaphore with waiters is rejected, and thread exit removes thread-owned semaphore and execute-drain waiters; the OSL now has eight distinct kernel-owned IOAPIC interrupt slots, including SCI and other firmware-requested lines; x86-64 QEMU boot initializes tables and namespace, reads FADT SCI, enables ACPICA and registers its IOAPIC route | AArch64 builds and links the ACPICA core archive plus a port of the memory, allocation, synchronization, worker-queue, and timer OSL services; both VMMs now resolve supervisor virtual addresses through active page tables (including huge/block mappings and rejecting EL0/ring-3 mappings), and ACPICA `AcpiOsGetPhysicalAddress` uses that translation instead of assuming every mapping is an HHDM alias. Limine RSDP/HHDM values are supplied to the OSL; a GICv2 kernel-owned SPI callback API supports level and edge trigger configuration and remains exclusive with user IRQ capabilities. The ACPICA OSL accepts an SCI route only when the FADT is not HW-reduced; QEMU virt advertises HW-reduced ACPI and uses GED events instead of a legacy SCI route. On a DTB whose root compatible list identifies `linux,dummy-virt`, the OSL admits only QEMU GED's documented 4-byte EREG at `0x09080000`, and still rejects any page overlapping RAM or another non-device memory region. QEMU `virt` boot validates ACPI tables and loads the DSDT AML namespace (47 devices / 241 namespace objects in the captured run), and now runs `AcpiEnableSubsystem(ACPI_NO_ACPI_ENABLE)`: FACS and fixed/GPE initialization run while the ARM platform-mode command is skipped; HW-reduced ACPI skips FADT SCI handler installation and enumerates ACPI0013 GED devices: supported exclusive, active-high edge or level SPI resources are routed to the GIC, IRQ context sets a per-route pending bit and wakes a dedicated GED worker, which invokes the device _EVT method with the GSI as its event number; repeated interrupts for one pending route coalesce until _EVT reads the device status; pending routes are selected round-robin to avoid starving a quieter GSI. The AArch64 implementation supports up to eight GED routes across legacy and extended IRQ descriptors, independently of ACPICA general-queue capacity. The round-robin GED worker compiles, links, and is runtime-verified on AArch64: `scripts/test-aarch64-ged-qmp.ps1` waits for the validated edge SPI 41 route, injects QEMU `system_powerdown` over QMP, and confirms `_SB.GED._EVT` completed for GSI 41 with a three-second post-event no-fault window. The script also verifies Limine path hashes before boot. `AcpiInitializeObjects(ACPI_NO_DEVICE_INIT)` installs supported address-space handlers and runs OpRegion `_REG`; device `_INI` remains deferred until device enumeration/power policy exists. Runtime boot loads the DSDT AML namespace (47 devices / 241 namespace objects) and continues through user tasks. QEMU virt boot confirms GED discovery and installation of the edge SPI 41 route; QMP `system_powerdown` injected a GED event and serial ring-buffer output confirmed `_SB.GED._EVT` completed on GSI 41. This verifies one event route; full power-state transitions and other GED event classes remain unverified. Device `_INI`, PCI config, port I/O, sleep, and power transitions remain unverified or unsupported on AArch64. On x86-64, table/namespace initialization has QEMU boot evidence; only SCI route has boot evidence; additional interrupt routes compile only; reserved-range UC maps are permanent, deduplicated and limited to 2048 distinct mappings / 16 MiB per request; finite semaphore timeouts have one-tick granularity; invariant-TSC/multicore timing, nonzero-segment PCI driver enumeration/writes, GPE delivery, sleep/power transitions and full device enumeration remain incomplete |
| CherryUSB | USB protocol/class stack | Upstream 1.6.1 vendored at `fd76ba101d829fff80272a2038c5caa89de9b42d` under Apache-2.0; x86-64/AArch64 archives include a kernel OSAL for kernel threads, direct-wakeup counting semaphores and owner-handoff mutexes, bounded message queues with blocked receivers, timer threads, critical sections and allocation, plus host core/hub/HID/MSC sources; the x86-64/AArch64 static archives compile upstream EHCI controller code; x86-64 also packages a Ring 3 controller service and manifest, but no boot-time HCD start or controller capability grant has runtime evidence; both QEMU architectures run startup checks for zero-timeout semaphore behavior, semaphore wakeup, mutex ownership handoff, and blocked message-queue receiver wakeup; waitable objects reject deletion while threads are queued, and thread exit unlinks thread-owned semaphore/mutex/mailbox waiters and transfers locks owned by exiting threads; the multi-HCD registration API is enabled in both build configurations; x86-64/AArch64 manifest drivers use bounded ELF loaders with W^X segment permissions; thread-handle and timer self-deletion defer freeing state until the callback returns; a separate pthread-based POSIX OSAL and host core/hub/HID/MSC archive compile for x86-64/AArch64 using the staged mlibc headers; POSIX timed waits use monotonic-clock condition variables to avoid wall-clock adjustments changing USB timeout durations, cancellation is disabled while a thread owns the nested global critical section, and deleting a semaphore/mailbox closes it, wakes blocked callers, waits for waiters to drain, and accounts for waiter cancellation; timer start/stop generations restart deadlines so an old wait cannot fire a newly restarted timer early; `scripts/run-wayland-qemu.ps1 -CherryUsbOnly` now runs an x86-64 Linux-ABI POSIX OSAL smoke covering finite semaphore timeout, blocked semaphore close/drain, bounded mailbox FIFO and blocked receiver wakeup, mutex handoff, restartable one-shot timer, and nested critical sections; the POSIX OSAL smoke passed in the Wayland+DPDK combined QEMU run on 2026-11-29 | No EHCI controller is initialized or runtime-tested; the POSIX OSAL runtime smoke now passes on x86-64, including alongside Wayland and DPDK EAL; the normal kernel and POSIX EHCI archives hide upstream CPU-pointer-to-device-address macros and deliberately select fail-closed stubs; an opt-in active EHCI path now uses a provider-owned IOVA slab, direction-limited payload leases, Bus Master gating and teardown, but the x86-64 standard build now packages a native Ring 3 EHCI service ELF and manifest with PCI class matching, BAR0 mapping, MSI endpoint binding, and one-shot child DMA delegation; no controller start, USB enumeration, class-device operation, or physical-hardware runtime acceptance has been verified; the xHCI directory has Phytium platform glue and prebuilt archives but no portable controller source; no USB enumeration or class-device runtime coverage; AArch64 driver ELF support is static ET_EXEC only; kernel thread cancellation waits for a safe scheduler point; HCD and class authority must be isolated with kernel-granted IRQ/DMA rights |
| lwIP | TCP/IP networking stack | Upstream commit `3aa95579e578b97b42d7871fe480f2601313066e`; core, IPv4, Ethernet, DHCP/DNS, TCP/IP thread, netconn, socket, error and netbuf sources build as freestanding x86-64/AArch64 archives; a scheduler-backed `sys_arch` port implements bounded mailboxes, direct handoff/wakeup for semaphore, mutex and mailbox waiters, with FIFO semaphore token handoff and FIFO mutex/mailbox wake queues; binary semaphore grants are reserved until consumed or returned on thread exit, workers, tick-based time, per-thread socket errno and kernel-entropy-backed random values; both boot paths start `tcpip_init` and the IPv4 loopback service; x86-64 polling NIC supports Intel 82540EM/e1000 and 82574L/e1000e, clears inherited PCI bus mastering, uses scoped VT-d domains and `vtd_dma_buffer_alloc_auto/free`, which supplies zeroed buffers and a conflict-checked 32-bit IOVA aperture: RX pages are device-write-only, TX pages device-read-only, and descriptor pages bidirectional; release disables Bus Master, removes IOVA mappings and drains VT-d before returning frames. QEMU places e1000e behind a root port whose ACS checks pass and confirms TX/RX frames plus DHCP; the updated allocator and e1000e path pass QEMU VT-d TX/RX, DHCP (`10.0.2.15`) and isolated AHCI sector-read/revocation smoke (`build/qemu-x86-vtd-dma-revoke-selfcheck.log`); the x86-64 Linux IPv4 socket adapter converts Linux/lwIP `sockaddr_in` layouts for bind/connect/accept/name queries, and QEMU verifies a dynamically linked mlibc TCP loopback client/server data and endpoint-address round-trip plus `poll`/`ppoll` readiness; the adapter also implements socket lifecycle, bounded message I/O, lwIP-supported socket options, nonblocking, fstat and lseek | The TCP smoke covers only IPv4 loopback; external network applications remain unverified; the e1000 backend polls RX rather than using interrupts; AArch64 QEMU describes 32 virtio-mmio slots and indexed FDT discovery is runtime-verified, but the NIC is not started because no SMMU DMA isolation domain is active; its Linux IPv4 socket adapter runs on loopback in the dynamic mlibc QEMU smoke, which verifies TCP client/server request-response, endpoint address queries, `fstat` socket types and readiness polling, plus UDP `sendto`/`recvfrom` payload and peer address/port round-trip, including empty-to-readable `poll` transitions in both directions; `SO_REUSEADDR`/`SO_TYPE` Linux-to-lwIP option translation is runtime-tested; other `getsockopt`/`setsockopt` options (bounded to 128-byte values), `getpeername`, `shutdown`, descriptor duplication (`dup`/`dup3` and `F_DUPFD*`), basic `fcntl`, and socket-aware `ppoll` paths beyond the tested readiness flow remain without runtime coverage; IPv6, ancillary messages and lwIP-unsupported socket options are unavailable; lwIP sys_arch semaphore/mutex/mailbox queues use thread-owned waiters, unlink them on thread exit, and transfer locks held by an exiting thread; kernel callers must use tcpip/netconn/socket context rather than enter raw APIs concurrently |
| SPDK | User-space storage/NVMe framework | Upstream source shallow-cloned at `76160e965c66e6ea23e85a74da18b6c86ad9d072` (BSD-3-Clause); pinned DPDK submodule present at `37a1a9b926b4678141931f2f22e7a877b5b565c2`, other optional submodules absent; `lib/env_os` is now selectable as an SPDK environment and implements primary-process/single-core init, aligned normal/DMA allocation, device-scoped `spdk_vtophys`, aligned allocator and process-local named memzones with duplicate-name revalidation under the commit lock, thread launch, and monotonic ticks; `scripts/build-spdk-os-env.ps1` compiles standalone static archives for x86-64 and AArch64; `no_pci` remains the default, and an opt-in backend now enumerates only one manifest-assigned PCI function, matches registered SPDK PCI ID tables, maps only its explicitly supplied BAR capabilities with overflow-checked page rounding and subtraction-based virtual-range bounds, and mediates config reads plus the kernel-restricted command/BUS_MASTER updates; global PCI scanning, hotplug, and interrupt delivery are unsupported; x86-64 has capability-scoped PCI identity/BAR queries and read-only assigned-device config access, plus `SYS_DEVICE_PCI_COMMAND_UPDATE` for only the Memory Space Enable and INTx Disable command bits (Bus Master and message interrupts remain controlled by dedicated kernel APIs); MMIO, IOMMU DMA map/unmap, kernel-selected DMA IOVA allocation with 32..48-bit address-width limits, and `SYS_DMA_MAP_AUTO_ALIGNED` for power-of-two IOVA alignment up to 2 MiB; device-derived MSI-X vector API has a kernel-owned protected table (up to eight global vectors), plus single-vector MSI fallback through `SYS_IRQ_MSI`; aligned contiguous MemoryObjects can be mapped with 2 MiB user page leaves and are charged to broker quotas; `kernel/user/spdk_os_dma.[ch]` supplies the fixed-VA, bounded 64-slot DMA arena; x86-64 QEMU smoke verifies the large mapping; current AHCI source requests a 32-bit IOVA and contains an ATA IDENTIFY/LBA48 endpoint block service for read/write/flush | The environment archive has compile evidence only; DMA and allocation APIs have not been runtime-accepted, and `SPDK_MALLOC_SHARE` is primary-process local only. AArch64's device DMA syscall remains unsupported without an active SMMU. An opt-in x86-64 NVMe driver exposes bounded live read/write/flush requests over a capability-backed endpoint RPC and QEMU verifies mounted lwext4 read/write/sync/unlink on the NVMe namespace. Requests stage through a pre-mapped device-scoped DMA area capped at 1 MiB. QEMU also verifies 16 KiB multi-page PRP I/O and an exact-readback 1 MiB request split at the controller's 512 KiB MDTS limit. The AHCI driver now mounts block-device ID 3 read-only at `/sata` through lwext4. No hot-unplug/restart lifecycle, physical NVMe coverage, or general SPDK service is implemented |
| DPDK | User-space packet-processing framework | Upstream SPDK-pinned DPDK source present at `37a1a9b926b4678141931f2f22e7a877b5b565c2` (version 26.03.0; per-file SPDX licensing); explicit `-Dos=true` OS ABI selector; `lib/eal/os/dpdk_os_pci.[ch]` provides single-device capability primitives, `drivers/bus/pci/os/pci.c` bridges PCI scan/config/BAR/MMIO, and `lib/eal/os/dpdk_os_dma.[ch]` provides a 64-slot MemoryObject DMA arena, range/IOVA validation, counted map leases, and failed-revocation recovery; PCI DMA map/unmap uses exact-IOVA leases and cleanup rejects outstanding leases; `lib/eal/unix/eal_unix_memory.c` checks address hints without `MAP_FIXED`; OS `rte_os.h` supplies mlibc-compatible CPU-set operations; `scripts/build-dpdk-os-meson.ps1` reproducibly configures the OS Meson target and builds static/shared libraries with PCI and ring-mempool buses; fresh x86-64 and AArch64 builds completed all 608 and 595 compile/link/symbol-check steps respectively (the net/ring PMD compiles for both targets); x86-64 QEMU boots a dynamically linked smoke app and verifies EAL initialization, lcore discovery, worker launch/join, cleanup, and a 64-byte software packet loopback through the `net_ring` PMD (`DPDK ring PMD TX/RX payload PASS`) using a Westmere CPU model that supplies the DPDK corei7 ISA baseline; the fixed 4 KiB no-hugepage memseg backend, primary-process EAL, memory/heap/tailq/TSC/service/bus initialization, worker thread handshake, alarm cancellation, cleanup, and device-scoped IOVA rules are included | The smoke run uses `--no-pci --no-huge --no-shconf`; the ring PMD test is an in-process software loopback, so it does not verify DPDK PCI discovery, physical PMD probe, hardware packet RX/TX, or hardware DMA. Assigned-device discovery still needs QEMU runtime validation; RX epoll/interrupt and PCI UIO remap APIs return `-ENOTSUP`; PCI has no validated VA-capable IOMMU; Ethernet still uses the kernel e1000/e1000e lwIP driver; no user-space NIC queue service or complete POSIX/runtime surface; AHCI block RPC polls and message-interrupt runtime coverage remains limited to an earlier one-controller probe |
| FatFs | FAT filesystem library | Pinned core plus the official R0.16 Unicode-table compression replacement build as freestanding archives for x86-64 and AArch64; heap-backed, re-entrant LFN is enabled with a UTF-8 API and a 765-byte directory-name buffer; LFN scratch allocations are reclaimed on thread exit; both boot flows make a bounded kernel-owned RAM copy of a FAT12 boot module, register it as block device 0 and mount it at `/`; x86-64 Linux smoke reads `/README.TXT` byte-for-byte through `openat`/`read`; AArch64 opens the same path through VFS and verifies every byte; `FF_VOLUMES=10` maps logical drives 0..9 to matching block-device IDs, with per-drive mount state and a mount-context-aware VFS adapter that normalizes mount-relative paths to FatFs root paths; x86-64 mlibc QEMU now creates and removes a directory/file on the FAT12 root via `mkdir`, `openat`, write, sync, rename, unlink and `rmdir`; x86-64 boot probes FatFs on AHCI drive 3 before falling back to lwext4; GPT support validates the protective MBR, header and partition-array CRCs, checks usable ranges and rejects overlapping partitions, then can publish read-only partition block slices for FatFs IDs 4..9; drive-0 `diskio` bridge and VFS file/directory/stat/mutation/sync/truncate adapters; VFS `statfs` reports FAT cluster capacity, available clusters and read-only state; FatFs object locking is enabled for up to 32 simultaneously open files/directories; volume and system mutexes use scheduler-blocked FIFO owner handoff with bounded timeout; live mutex recreation is refused, and thread exit poisons the held volume and fails queued waiters; poison survives unmount/remount and recursive acquisition fails, so a partial metadata update is not exposed through a released lock | Runtime file read is verified on x86-64 and AArch64 QEMU; x86-64 mlibc verifies FAT12 file mutation and AArch64 dynamic mlibc enumerates the FatFs root and verifies `fstat`/`S_ISDIR` on the directory fd via `AT_EMPTY_PATH`, then creates a short-name directory/file, writes, syncs, reads back, checks metadata, renames, unlinks and removes the directory; AHCI FAT auto-detection is exercised before the ext4 fallback; the GPT partition discovery path has QEMU verification, while GPT FAT partition mounts remain compile-only; RAM volume is volatile and is not physical storage; a dedicated LFN runtime case is not yet verified; `FF_FS_LOCK=32` builds on both targets but open-file delete/rename exclusion has no dedicated runtime acceptance; concurrent user access remains unverified; boot-time VFS mounts are sealed before user services start; the Linux ABI serializes shared file positions in-process with the FIFO sleepable VFS lock, while native VFS callers must serialize cursor operations themselves; cross-process shared descriptors are not implemented |
| lwext4 | ext filesystem library | Upstream source at `b2d8fe025940cf4091fc40334aedd64d56034cdc` under BSD-3-Clause; all upstream `src/*.c` files build as freestanding x86-64/AArch64 archives; both QEMU boot paths copy a block-image module into RAM, register block device 1, and mount it read-write at `/ext` through the lwext4 blockdev/VFS bridge; bounded multi-mount support allows additional volumes such as `/nvme` and read-only `/sata`; kernel acceptance creates, writes, syncs, reads back, and unlinks files; a two-worker check runs independent file operations on four-CPU x86-64 QEMU and an interleaved two-worker check runs on single-CPU AArch64 QEMU; x86-64 Linux smoke reads `/ext/README.TXT` and exercises `openat`/`write`/`fsync`/`lseek`/`read`/`unlinkat`; AArch64 Linux raw-syscall smoke also creates a file, writes, syncs, reopens and byte-verifies it, then unlinks it; AArch64 dynamic mlibc QEMU smoke creates and removes a directory and file, writes, syncs, reads back, renames, checks metadata, and removes them through the VFS; boot-time `ext4_recover` and journal startup run for journaled volumes; x86-64 and AArch64 QEMU verify recovery/startup on generated volumes left mounted with their journals active; x86-64 AHCI startup now uses the shared GPT scanner and attempts read-only FatFs or lwext4 mounts on bounded partition slices, while the isolated AHCI block service continues to expose a read-only `/sata` fallback for non-GPT ext volumes; the shared ext4 lock now uses scheduler-backed FIFO sleep and direct ownership handoff, allowing block I/O RPCs to wait without holding a spinlock; forcibly terminating an owner during an incomplete filesystem operation poisons the lock and fails closed because ext4 cannot roll that operation back; path temporaries for syscall and metadata lookup are heap-backed to fit the per-thread kernel stack; `statfs` reports ext4 block/inode capacity through mounted-superblock statistics; truncate extension is capped at 16 MiB per operation | Runtime file and directory mutation, create/write/sync/read/unlink, Linux ABI write round-trip, and two-worker independent-file operations are verified on x86-64 and AArch64 QEMU; current standard writable smoke volume is volatile RAM and has no journal; journal recovery is verified on both QEMU architectures but not on physical storage; an x86-64 QEMU test exercised AHCI GPT OS_DATA partition discovery and a read-only ext4 `/usr` mount through the isolated block service, while the raw-ext `/sata` path has separate read-only QEMU evidence; arbitrary GPT media, physical storage, true interrupted-transaction power-loss consistency, shared-file descriptor races, and cancellation remain unverified |
| libfdt | Flattened Device Tree parser | Vendored at pinned upstream revision; all 10 upstream C files build as a freestanding archive; AArch64 kernel calls `fdt_check_full`; QEMU AArch64 `virt` runtime validates its generated device tree and discovers PL011/GICv2/PL031 resources for an isolated manifest driver; local bounded FDT adapter supports indexed discovery of repeated root-bus compatible nodes with caller-selected minimum MMIO size, while the existing helper still rejects ambiguous unique-device matches; QEMU AArch64 startup now runtime-verifies discovery of all 32 `virtio,mmio` windows | Runtime evidence covers QEMU's generated tree only; malformed-tree fuzzing and physical firmware DTBs remain unverified; virtio window discovery does not authorize MMIO or DMA; local device policy remains in the adapter |
| Mesa | OpenGL/Vulkan userspace graphics stack | Official Mesa 26.3.1 release archive acquired (SHA-256 `4e4e438eac7b840a9383988cbb7c08dad8041da544b9319fc26d319fa7348961`) and extracted under `third_party/mesa-26.3.1`; source inspection selected Gallium `softpipe` as the first target because it avoids LLVM and GPU-driver requirements; `scripts/build-mesa.ps1` builds against staged mlibc, its pinned freestanding C++ headers, and Linux UAPI headers for x86-64 and AArch64, producing `libsoftpipe.a`, `libglapi.a`, and the x86-64 `libmesa_sse41.a`; a vendored LLVM 23.1.6 libc++/libc++abi port builds PIC static C++ runtime archives for x86-64 and AArch64 with localization disabled because mlibc lacks the locale C API; the required LLVM libc shared float-conversion sources are included; optional EGL configuration resolves pinned libdrm 2.4.133 and produces x86-64 and AArch64 libEGL and Gallium softpipe shared ELF libraries alongside Mesa static archives; `kernel/user/linux_mesa_egl_demo.c` and `scripts/build-mesa-demo.ps1` link dynamic SDL3/EGL demos for both architectures; the generic read-only `/lib` module VFS resolves bounded `lib:<filename>` modules, and both full boot builds package the demo, EGL/Gallium, `libdl`, and `librt` modules with hashed Limine paths; x86-64 root smoke uses `kernel/user/display_surface.h`, a capability-bound userland RGB surface helper with checked map geometry, pixel-mask packing, rectangle drawing and explicit unmap | `llvm-readobj` confirms both EGL/Gallium DSOs and both demo ELFs are ELF64 for their target architectures; full x86-64 and AArch64 kernel/image builds pass; x86-64 QEMU maps the 17.2 MiB `libgallium` DSO; Mesa initializes SDL and EGL, creates a pbuffer and EGL 1.5 context, resolves GL entry points, renders through Gallium softpipe and presents a 1280×800 frame; both Wayland and Mesa PASS markers were observed in the same 1 GiB QEMU boot after raising the x86-64 per-process mmap interval table to 1,024 slots and global user-owned page cap to 131,072 pages; Wayland now releases its framebuffer session before the sequential Mesa smoke, and `-RequireMesa` waits for both markers; AArch64 QEMU now loads the 17.38 MiB libgallium DSO and initializes EGL/creates a pbuffer after raising the single-mmap ceiling from 16 MiB to 64 MiB; AArch64 QEMU now creates an EGL 1.5 context, renders through Gallium softpipe, presents a 1024×768 frame, exits status 0, and remains fault-free through the runner post-exit grace window (`scripts/run-aarch64-wayland-qemu.ps1 -RequireMesa -WaitSeconds 90`); direct display-surface runtime verification remains absent; this verifies software rendering only, while hardware GPU acceleration remains a separate graphics-device/driver project |
| SDL3 | Cross-platform multimedia/application library | Official SDL 3.4.20 source pinned at `f00dc919ca35b9756316e86c4777392de442f9b2` under zlib; local patches add `SDL_PLATFORM_OS`, static dynapi selection and the framebuffer video driver; `scripts/build-sdl3.ps1` builds a static POSIX/pthread archive and stages public headers for x86-64 and AArch64 against mlibc; both ordinary architecture build scripts invoke it when mlibc headers are available; the bootstrap enables SDL's generic software renderer, POSIX filesystem/timers, pthreads and `dlopen`, includes the OS-specific fullscreen-only framebuffer video backend using the authorized Linux display extension; builds and packages a dynamic SDL3 fullscreen demo ELF for x86-64/AArch64 with libc, pthread and libm dependencies; x86-64 QEMU boots the dynamic demo and verifies software drawing plus framebuffer presentation at 1280x800, clean status-0 exit, and continued M5/M9/M10 operation; both architecture builds pass | The dedicated SDL3 demo passes on x86-64 and AArch64 QEMU; the AArch64 runner uses a temporary ESP that disables only the Mesa demo tag, verifies all boot-path hashes, then checks drawing/presentation, status-0 exit and a post-exit fault window; AArch64 Limine requests page-aligned 1024x768x32 and uses a kernel-only partial-page reservation plus a bounded row-present syscall, so an unclassified framebuffer tail is never mapped into the Linux process; the row-present fallback has AArch64 runtime acceptance; the previous 800x600 direct mapping was rejected because its last page extended 1 KiB beyond the classified framebuffer range; x86-64 now initializes the i8042 controller with bounded waits, enables set-2-to-set-1 translation with device IRQs disabled, polls keyboard and acknowledged PS/2 mouse data into SDL through a display-authorized Linux extension; SDL exposes key events, relative motion and three buttons, adding the mouse only after its first event; the ordinary AArch64 SDL profile exposes PL011 text-derived keyboard events but no pointer events; a separate Wayland-only serial pointer profile tests the mouse packet parser and compositor route, and does not wire pointer input into SDL3; PS/2 wheel/extra buttons, audio and a window compositor remain unavailable; the Mesa EGL demo is runtime-tested on x86-64 and AArch64; both use software rendering, and hardware GPU acceleration remains separate |
| mlibc | C library for the OS userland | Upstream source vendored at `c347931f4b12a10c9151c7087f9df4f95335a3f3` under MIT; `scripts/build-mlibc-headers.ps1` reproducibly stages 308 Linux/POSIX headers for x86-64 or AArch64; static/shared libc and loader artifacts compile for both architectures; x86-64 dynamic PIE runtime verifies `/lib/ld.so`, libc mapping, `main()`, TLS, `printf`/`fflush`, pthread create/join and TLS, mutex/condition-variable wakeup, IPv4 TCP loopback, `poll`, and clean exit; AArch64 QEMU verifies dynamic PIE interpreter startup, libc/libpthread loading from `/lib`, main entry, initial TLS, `pthread_create`/`pthread_join`, per-thread TLS isolation, futex wait/wake, `fstat`/`S_ISSOCK` on TCP listener, client and accepted sockets, and clean continued kernel operation; AArch64 Linux file syscalls compile with `openat`/`unlinkat` (`AT_REMOVEDIR`)/`mkdirat`/`renameat`/`newfstatat` relative to `AT_FDCWD` or an opened directory fd, `fstat` on file/directory/socket descriptors, `getcwd`/`chdir`/`fchdir`, `faccessat`, `O_DIRECTORY`, and `getdents64`; `AT_FDCWD` relative paths use the process current working directory; the AArch64 `stat` ABI layout has compile-time size and offset assertions; AArch64 dynamic mlibc QEMU runtime verifies `getdents64` and directory `fstat` on FatFs `/` and lwext4 `/ext`, relative `openat(dirfd, "README.TXT")` and byte-exact lwext4 read, file `fstat`, path `stat`, `access(R_OK)`, `getcwd`/`chdir`/`fchdir`, and directory/file mutation on both FatFs and lwext4 through directory-fd-relative `mkdir`, `openat`, `renameat`, `fstatat`, and `unlinkat`, followed by `rmdir`; `renameat` resolves through `renameat2(flags=0)` in mlibc; AArch64 `ppoll` scratch arrays are heap-backed and sized to the requested descriptor count; the read-only `/lib` module VFS now supports `opendir`/`readdir` over validated `lib:` boot modules; `/lib` `getdents64`, `statfs`, and `fstatfs` have build evidence only, with no runtime acceptance; remaining new file syscall paths are also build-only; AArch64 Linux IPv4 socket operations (`socket`, `bind`, `connect`, `listen`, `accept`/`accept4`, name queries, `shutdown`, `sendto`/`recvfrom`, `getsockopt`/`setsockopt` (bounded to 128-byte values), socket `read`/`write`/`readv`/`writev`, descriptor duplication (`dup`/`dup3` and `F_DUPFD*`), basic `fcntl`, socket-aware `ppoll`, `ioctl` non-terminal `ENOTTY`, stdio-stream `lseek` `ESPIPE`, and monotonic `clock_nanosleep` (relative and absolute deadlines)) run in a dynamic mlibc QEMU smoke: pthread TLS, IPv4 TCP loopback client/server request-response across multiple iovecs, UDP `sendto`/`recvfrom` payload and peer endpoint round-trip, `SO_REUSEADDR`/`SO_TYPE` option translation, empty-to-readable `poll` transitions, absolute `clock_nanosleep`, `printf`, `fflush`, and continued kernel operation pass on AArch64; the AArch64 Linux loader uses a 64 KiB stack, private file snapshots, bounded `MAP_FIXED` replacement within owned mmap reservations, and subrange `mprotect`; a separate bounded raw Linux AArch64 ELF verifies common file, clock, random, memory, `brk`, FatFs and lwext4 syscalls | This is a narrow Linux ABI slice, not broad Linux application compatibility; child-process creation (`fork`) remains unsupported; `wait4`/`waitid` validate basic arguments and return `ECHILD` because no child process can be created yet; signal delivery, shared futexes, PI robust futexes, full pthread APIs, socket breadth, terminal/device ioctls, and many syscall families remain unimplemented; non-PI self-exit robust cleanup exists, but external-kill cleanup and cross-thread-group robust queries remain unsupported (same-group queries are supported); x86-64 `execve` has QEMU runtime evidence for the passed `argv`/`envp`; AArch64 `execve` has QEMU runtime evidence for passed `argv`/`envp`; AArch64 has loopback runtime coverage only, with no isolated external NIC on the current QEMU virt path |

AArch64 Linux `statx` now shares the 256-byte ABI definition with x86-64 and
returns VFS basic-stat fields for `dirfd` paths and `AT_EMPTY_PATH` file,
directory, socket, or open standard-stream descriptors. AArch64 `fstat` and
`newfstatat(AT_EMPTY_PATH)` use the same descriptor lookup. Open standard
streams are reported as character devices, while closed descriptors retain
`EBADF`.
Timestamp bits remain clear because VFS does not provide timestamps. The
syscall compiles and links into both kernel images; runtime coverage has not
yet been added.

AArch64 now also implements `prlimit64`, which mlibc uses for `getrlimit()`.
It returns the kernel's fixed per-process limits, accepts PID 0 or the current
thread group, and rejects attempts to change limits with `EPERM`, matching the
x86-64 policy. This path has compile/link evidence only.

Both Linux personalities implement `getppid()` as 0 for boot-launched tasks;
the kernel currently has no Linux parent-process/fork model. The syscall paths
compile and link on both architectures, but have no runtime acceptance yet.

Both full architecture build scripts invoke `build-mesa-demo.ps1` after SDL3
and package Mesa softpipe/EGL into the boot image. x86-64 QEMU renders and
presents a 1280x800 frame. AArch64 QEMU now creates an EGL context, makes it
current, renders with softpipe, and presents a 1024x768 frame. The AArch64
demo then requests `exit_group` with status 0; the QEMU acceptance waits two
seconds after that request and rejects EL0 faults or kernel panics, so render
and process-exit acceptance both pass. The per-process AArch64 mapping budget was raised
from 128 MiB to 512 MiB after the Mesa context initialization exhausted the
old limit; per-thread kernel stacks were raised from 16 KiB to 64 KiB after
the larger graphics workload exposed a kernel stack fault. These limits
remain bounded by the global user-page allocator cap.
`llvm-readobj --needed-libs` confirms for both architectures that the demo's
DT_NEEDED set (`libEGL.so.1`, libc, libdl, libm, libpthread, librt) and the
EGL-to-Gallium dependency are covered by the modules staged in the boot image.

VFS mount registration, lookup snapshots, and boot-time sealing share a short
IRQ-safe spinlock. This closes the race where `vfs_mount()` could observe an
unsealed table, then publish a mount after another CPU had sealed it. The lock
is released before any backend callback or block I/O, so mount-table safety
does not extend a spinlock across filesystem work. Mount descriptors are
immutable after publication and remain address-stable for open VFS objects.

FatFs GPT mounts now carry immutable per-mount read-only state into the VFS
backend, so a later writable mount of the same drive cannot change the earlier
mount's policy. Write/create/
append/truncate opens and write/truncate/mkdir/unlink/rename operations are
rejected before entering FatFs; the block-slice layer independently denies
writes as a second boundary. lwext4 mounts now carry the same read-only policy
through VFS file and namespace mutations into the blockdev adapter; read-only
blockdev close no longer tries to flush a device that rejects writes. The raw
AHCI FAT fallback also registers as a read-only VFS mount, matching the
read-only storage policy for discovered AHCI media.

The GPT scanner validates both primary and backup headers, CRCs, geometry,
and byte-identical partition arrays before publishing any partition slices.
It registers slices read-only and rejects malformed GPT media instead of
falling back to mounting the entire disk. The AHCI GPT integration is now
exercised in QEMU with an OS_DATA GPT disk. The AHCI
driver verifies its GPT header and registers the block service, and the kernel
mounts the single partition read-only at `/usr`. Physical GPT media remain
unverified.

`scripts/build-lwext4-journal-image.ps1` builds a host-side lwext4 image
generator. It creates a 2 MiB ext4 volume with journaling enabled, writes the
same `/README.TXT` used by the kernel smoke, starts journaling, and omits a
clean unmount so boot-time recovery can be exercised. With the matching Limine
module digest regenerated, x86-64 QEMU logs
`lwext4: journal recovery and startup PASS`, then passes the existing lwext4
file-operation, two-worker, mlibc filesystem, and later kernel checks
(`build/qemu-x86-lwext4-journal-recovery.log`). The reproducible runner
`scripts/run-lwext4-journal-qemu.ps1` handles the temporary module swap,
Limine digest generation, QEMU assertions, and restoration of the ordinary ESP.
The same generated volume passes on AArch64 QEMU, including the AArch64 lwext4
file-operation and M11 kernel checks
(`build/qemu-aarch64-lwext4-journal-recovery.log`);
`scripts/run-aarch64-lwext4-journal-qemu.ps1` reproduces this run and restores
the AArch64 ESP after its assertions.
A 4 MiB test volume did not mount because its full-image heap copy exceeded
available kernel heap capacity; the 2 MiB journaled volume fits.

VT-d DMA buffers now have checked CPU-address-to-IOVA and IOVA-to-CPU helpers
that reject zero-length and out-of-buffer ranges. The e1000 startup self-check
exercises successful round-trip translation and verifies that ranges crossing
the allocation boundary are rejected; the x86-64 QEMU run is recorded in
`build/qemu-x86-vtd-buffer-address-api.log`. CherryUSB EHCI uses a separate
provider-owned descriptor slab and staged payload mappings in its opt-in
active path; it does not yet use these generic translation helpers.
The isolated-driver `driver_dma_iova_for_range()` and `driver_dma_cpu_for_iova()` helpers provide bounds-checked translation only within a live DMA subrange; the NVMe driver now derives its queues, PRP list, and data window, and the AHCI driver derives its command/data pages through these checks (compile evidence only). The `driver_dma_buffer_destroy()` helper also binds cleanup to
the Device capability used at allocation. If explicit DMA or CPU unmap fails,
it revokes the MemoryObject capability as a synchronous fallback; the kernel
removes derived DMA leases or quarantines the device and disables its IOMMU
domain before memory can be released. If capability revocation itself fails,
the helper preserves state for a later retry.
`driver_dma_buffer_create_direction_ex()` maps `TO_DEVICE`, `FROM_DEVICE`,
and `BIDIRECTIONAL` transfers to explicit IOMMU permissions; the current NVMe
and AHCI command/data arenas use the bidirectional form. This gives future
packet and USB transfer buffers a direction-specific mapping API.
`kernel/user/driver_dma_pool.h` now adds a bounded Ring 3 suballocator over one
capability-backed IOMMU mapping. It tracks up to 256 live regions, reuses freed
holes with aligned first-fit allocation, zeros both newly allocated and freed
regions, and pairs per-pool allocation IDs with a generation advanced on pool
destruction so stale region handles cannot free a later allocation at the same
address across pool lifetimes. CPU↔IOVA translation accepts only ranges wholly
inside a currently live region. The caller must still wait for device
completion or stop the controller before freeing a region; the pool cannot
establish hardware quiescence itself. Pool direction is fixed at creation, so
separate mappings can grant device-read access for OUT staging and device-write
access for IN staging. `driver_dma_pool_stage_to_device()` copies an OUT payload
into a tracked lease; `driver_dma_pool_stage_from_device()` allocates a zeroed
IN lease; and `driver_dma_pool_complete_from_device()` validates the completed
byte count, copies only those bytes back, then clears and releases the lease.
The AHCI driver allocates its command/data arena through this helper; its
x86-64 source compiles and links, but the AHCI QEMU runtime path has not been
rerun after the pool refactor. The same pool is useful provider plumbing for
EHCI, but each controller still needs its own authorized provider and runtime
acceptance.
The kernel CherryUSB build makes `usb_hc_init()` return `USB_ERR_NOTSUPP`
before touching controller registers and links only EHCI `USB_ERR_NOTSUPP`
stubs. The normal kernel and POSIX archives remain fail-closed because no OS
controller/device DMA provider is registered. Separately, the opt-in active
EHCI source now has a checked DMA-backed path: a provider must be registered
for the bus before initialization; the HCD allocates one 4 KiB-aligned lease
for QH/qTD pools, async/periodic heads, and the frame list; CPU↔IOVA conversion
and IOVA-to-descriptor lookup are restricted to that live slab and its 32-bit
EHCI address range. Setup packets and transfer payloads use separate leases.
Setup is device-read-only; payload leases are device-read-only for OUT and
device-write-only for IN. OUT bytes are copied into staging before submission;
only the actual completed IN byte count is copied back after CPU sync. Control
transfers are capped at 16 KiB and all transfers are bounded by the qTD pool.

Only synchronous control, bulk, and interrupt URBs with a nonzero timeout are
accepted by this active source path. Asynchronous URBs and isochronous transfers
are rejected. The HCD stops schedules while editing descriptor lists, syncs
the descriptor lease around device ownership, and removes timed-out QHs before
releasing payload leases; asynchronous cancellation also waits for EHCI's
async-advance handshake. If list validation or synchronization leaves device
ownership uncertain, the HCD stops the controller and retains leases for
deinit-time reclamation. Deinit waits for halt and controller reset before
releasing payload and descriptor leases. The active HCD is integrated into the
isolated Ring 3 CherryUSB host service with manifest-granted PCI Device, BAR,
IRQ and DMA Broker capabilities. The retained AArch64 QEMU evidence confirms that the virtual USB keyboard interface enumerated and delivered a HID keyboard event to Wayland. A later USB mouse pass was reported, but the referenced log is unavailable and the retained evidence does not establish a USB mouse interface or event; mouse input through PL011 serial injection is separate evidence. Treat USB mouse runtime support as unverified. Physical USB controllers and devices are also unverified.
The standalone user-mode stack archive can be rebuilt for either architecture
with `scripts/build-cherryusb-posix.ps1 -Architecture x86_64` or
`scripts/build-cherryusb-posix.ps1 -Architecture aarch64`; it uses mlibc's
staged pthread headers and also compiles the EHCI unavailable stubs. This is a
default stub-only POSIX archive: it provides no isolated USB service,
controller-capability binding, DMA-provider binding, enumeration, or runtime
controller coverage. Both full architecture build scripts
invoke this target when the staged mlibc pthread headers are available; the
x86-64 and AArch64 full builds have each completed successfully with their
POSIX CherryUSB archive generated.
An explicit opt-in active-HCD archive is available with
`scripts/build-cherryusb-posix.ps1 -Architecture x86_64 -ActiveEHCI` (and the
corresponding AArch64 compile target). It includes
`kernel/user/cherryusb_ehci_dma.c`, a Ring 3 provider adapter that allocates a
separate MemoryObject and IOMMU mapping for each EHCI DMA lease. The x86-64
adapter maps setup/data access to device-read or device-write permissions,
uses a 32-bit IOVA limit, and uses coherent-DMA memory fences. Its AArch64
initialization fails closed because this OS does not yet provide a validated
SMMU/cache-maintenance backend. The active archives compile, but no controller
service binds a PCI device/BAR/IRQ capability to this provider yet.
The `-ActiveEHCI` POSIX target is compile-only: its DMA provider invokes this
OS's capability syscall ABI, so the archive is not a runnable Linux USB
application. A native Ring 3 service still needs an OSAL that creates
same-group user threads and delegates only its required capabilities. Driver
manifests now allow `grant` on a Memory Broker only when explicitly requested;
the default remains write-only, as documented in `docs/driver-manifests.md`.
EHCI qTD, QH and iTD hardware objects contain only controller descriptor
fields; URB pointers, allocation flags, transfer bookkeeping and semaphore
handles live in CPU-only sidecars. QH list removal and interrupt scans reject
nodes outside the software descriptor pool and bound traversal to the pool
size; qTD reclaim and cache-flush walks are also bounded and validate each
linked descriptor before dereferencing it. The completion-side qTD walk has a
hard pool bound, validates each sidecar against the owning URB, and rejects
residual byte counts larger than the programmed transfer or accumulated-length
overflow. The ordinary kernel and POSIX archives still link only fail-closed
stubs. The active source branch now accepts the synchronous URB subset above;
that compile-time path has no OS provider binding, enumeration, class-device
I/O, or runtime controller validation.

The EHCI private header defines a versioned, per-bus DMA-provider ABI with
allocate/release and CPU/device cache-sync callbacks, plus a Bus Master gate.
The Ring 3 adapter implements that gate with `SYS_DEVICE_BUS_MASTER` and will
not enable it until a live scoped DMA lease exists. HCD initialization disables
Bus Master before touching the controller, installs the descriptor IOVAs, then
enables Bus Master immediately before setting EHCI `RUN`; deinit waits for
halt/reset and disables Bus Master before releasing any DMA lease. Partial
initialization can be deinitialized without treating the controller as ready.
The ABI is registered by bus ID before `usbh_initialize()`, so CherryUSB's
bus-wide `memset` cannot erase the association. The normal OS builds remain
fail-closed until a USB service receives controller-scoped PCI/BAR,
DMA-broker, and IRQ capabilities and supplies the authorized MMIO/interrupt
lifecycle.

The source audit confirms that enabling ordinary URBs is not just an
address-cast fix: qTD buffer pages can span five page entries, and QH/qTD link
fields must be resolved through the live descriptor lease before dereference.
Bounded direction-specific payload staging and completion copy-back now exist
in the active branch. The OS still keeps EHCI disabled until a controller-
scoped Device capability provides DMA callbacks and authorized MMIO/IRQ access.
Any failed revoke must retain the lease or quarantine the controller; the
e1000 adapter is useful precedent but does not itself make EHCI operational.

On 2026-12-01, the active EHCI source branch compiled for x86-64 and AArch64,
both default kernel archives and both default POSIX archives rebuilt, and the
opt-in active-HCD/provider POSIX archives built for x86-64 and AArch64. The
active provider now includes capability-gated Bus Master enable/disable. These
are compile/link checks only. No EHCI controller, live Device capability,
USB device, QEMU enumeration, or physical hardware was exercised.

x86-64 QEMU's latest mlibc run (`build/qemu-x86-mlibc-retry.log`) reached
`main()` and exited with status 0. It verified directory-relative file
operations on FatFs/lwext4, pthread TLS, TCP request/response, UDP
`sendto`/`recvfrom` with peer address checks, and `poll` readiness. This
exposed and fixed Linux/lwIP `sockaddr_in` conversion on both UDP send and
receive, and increased lwIP's bounded netconn pool to 32. One preceding run
of the same image faulted in the dynamic loader while writing to `0x40000`,
then four later runs passed (the original retry plus three consecutive
repeats). A later VT-d DMA-revocation investigation run also completed the
dynamic mlibc sample through `main()`, file mutation, pthread/TLS, TCP and UDP
loopback, stdio flush, and clean status-0 exit without reproducing the fault
(`build/qemu-x86-vtd-dma-revoke-investigate.log`). This is another clean run,
not proof that the intermittent loader fault is fixed; keep monitoring startup
reliability in future changes.

The FatFs VFS adapter now zero-initializes its heap-backed `FIL` and `DIR`
objects before calling FatFs. Repeated AArch64 runs had exposed stale
`FIL.obj.attr` bits making a newly created regular file appear to `fstat` as
a directory; after the fix, three consecutive AArch64 runs and the x86-64
run pass the file mutation, UDP loopback, and architecture smoke checks.

ACPICA, CherryUSB, lwIP, FatFs and lwext4 are libraries/stacks that need an OS
adapter. SPDK and DPDK are user-space I/O frameworks, not kernel drivers. Mesa
and SDL3 are user-space graphics/application libraries. Building any of them
alone does not make the corresponding hardware or application ecosystem work.

### NVMe isolated-driver probe

The opt-in x86-64 NVMe path binds a device-derived MSI-X vector to a dedicated private IRQ endpoint and registers a separate private endpoint as the block service. It probes the QEMU namespace through IOMMU-mapped DMA. QEMU runtime coverage passes Identify, lwext4/VFS read/write/flush and create/write/sync/readback/unlink, multi-page PRP I/O, and a 1 MiB block read/write request split at the controller's reported 512 KiB MDTS limit, with exact readback comparison. This is one emulated x86-64 driver path; it does not provide SPDK or physical-device coverage. Hot unplug and driver restart are not implemented.
### CherryUSB native Ring 3 driver prototype

`scripts/build-cherryusb-ring3.ps1` builds a freestanding x86-64 CherryUSB
archive and links `driver-cherryusb-host.elf`. The standard x86-64 build also
generates its driver manifest and includes both modules in the Limine boot
image. The service matches one PCI EHCI function, maps its BAR0, binds a
device-derived MSI to a private endpoint, registers the generic PCI EHCI HCD,
and delegates Device DMA plus Memory Broker write authority to only the first
OSAL child (CherryUSB's hub worker). Timer workers receive no hardware caps.
The linker retains the CherryUSB hub, HID and MSC class table, and the small
freestanding stdio/`strtol` support resolves the service's runtime symbols.

This is compile/link and boot-image packaging evidence only. No controller
start, IRQ delivery, USB enumeration, HID input, MSC block publication, or
physical-device runtime path has been verified. The OSAL's waits currently
yield instead of blocking, and the upstream hub worker ignores the HCD init
return value; these are remaining runtime integration issues. The manifest
generator permits explicit `CAP_GRANT` only on a Memory Broker, matching the
kernel's scoped capability-transfer policy for service child threads.

## Dependency order

1. Stabilize the user ABI and add ELF process startup, dynamic linking, VFS,
   file descriptors, clocks, signals and thread synchronization. This is the
   base for mlibc and most user-space ports.
2. Port ACPICA behind bounded kernel OS-service hooks; retain the small early
   ACPI parser only where boot-time discovery needs it. Keep AML and policy
   evaluation outside unrelated drivers.
3. Add block-device and network-device service APIs, then real hardware drivers
   and isolation paths. Connect FatFs/lwext4 to block/VFS and lwIP to network
   interfaces/sockets; keep lwIP raw callbacks serialized in one network
   context until an OS-aware tcpip service exists.
4. Complete USB host-controller runtime initialization and stable HCD error
   reporting. The native x86-64 CherryUSB service is packaged; HID input, MSC
   block publication and controller runtime acceptance remain.
5. Extend the user-space PCI, DMA and queue interfaces for storage and packet
   frameworks; keep device management in isolated processes and require IOMMU
   isolation. Implement SPDK's replaceable `env` backend against the OS's
   capability-scoped PCI, BAR, DMA and thread/poller services first; SPDK does
   not require DPDK when another `env` implementation is supplied. Port DPDK's
   EAL and memory-segment model as a separate project, then add SPDK's DPDK
   backend only if needed. See the [SPDK porting guide](https://spdk.io/doc/porting.html)
   and [DPDK EAL guide](https://doc.dpdk.org/guides/prog_guide/env_abstraction_layer.html).
6. The kernel grants the validated framebuffer MemoryObject to the native
   root process and can grant it to an explicitly selected Linux process. The
   Linux extension ABI in `kernel/include/abi/linux_display.h` exposes bounded
   display info, direct map/unmap and kernel-copied present calls; the only mapping base is fixed and the
   mapped physical range is revalidated as boot framebuffer memory. Process
   exit and `execve` release the mapping lease. The SDL3 fullscreen framebuffer backend now has x86-64 QEMU runtime acceptance: the dynamic demo draws and presents at 1280x800 and exits cleanly. AArch64 builds the backend and demo, and the Limine entry requests 1024x768x32; the packaged config passes path hashing, but runtime mode selection is unverified. For a framebuffer whose page-rounded tail is not classified, PMM reserves the full physical pages before allocation while Linux receives no direct mapping; the new bounded row-present syscall stages each row in kernel memory and copies only visible pixels. SDL keeps direct mapping on fully classified x86-64 framebuffers and uses the row-present fallback when direct mapping is unavailable. The fallback builds on both architectures but has no QEMU runtime acceptance yet; the generated boot configuration launches a small SDL3 framebuffer demo when a validated display exists. `/lib` serves the bundled `libm.so` in addition to libc and pthread for this ELF. SDL3 now consumes a bounded keyboard event queue: x86-64 performs bounded i8042 setup at boot, enables set-2-to-set-1 translation with device IRQs disabled, then polls keyboard and acknowledged PS/2 mouse data from the BSP timer and maps key, relative-motion and three-button events into SDL through the display-authorized Linux extension; queue overflow emits a state-reset event so SDL releases keys and buttons instead of retaining stale pressed state; the ordinary AArch64 SDL profile exposes PL011 text-derived keyboard events but no pointer events; a separate Wayland-only serial pointer profile tests the mouse packet parser and compositor route without wiring pointer events into SDL3; PS/2 wheel/extra buttons and audio output are unavailable. SDL input itself is not separately QEMU-injection-tested, and neither architecture has physical-hardware input acceptance; the separate x86-64 Wayland QEMU path verifies keyboard and pointer events, while AArch64 UART text input now has a dedicated QEMU smoke verifying a synthetic `A` key press and release through `wl_keyboard`; this is serial-console input, not physical keyboard support. Move input behind a capability-based service and add an AArch64 input backend; add the display server, audio, shared buffers and presentation synchronization; bring up Mesa first with a software renderer, then add acceleration through an explicit graphics-device ABI.

Each port must record its upstream revision, license choice, local patches,
target architectures, build command, ABI assumptions and runtime acceptance
results. Unsupported API surface must be stated explicitly rather than
advertised as full compatibility.


## Wayland

Wayland 1.26.0 source is vendored under `third_party/wayland-1.26.0` (release archive SHA-256 `64176eaa46e4969903e286f8e5ef8331affc17fdf03ac9b58381d2b23162b7a3`, matching the published release checksum). `scripts/build-wayland-scanner.ps1` builds the upstream host-side protocol scanner with a local MinGW `strndup` shim. `third_party/libffi-3.8.2` is vendored separately and built as a static target library by `scripts/build-libffi.ps1`. `scripts/build-wayland-libraries.ps1` builds and stages upstream static `libwayland-client`, `libwayland-server`, `libwayland-cursor`, and `libwayland-egl` libraries plus headers for x86_64 and AArch64 under the corresponding `build/wayland-*-stage` directories. The private/util archives are internal build dependencies and are not installed by upstream Meson. Both architecture boot images now package a Linux-ABI Wayland framebuffer compositor/client smoke application.

On 2026-11-29, x86-64 QEMU passed isolated Wayland acceptance and a combined `-RequireMesa` run after adding interactive `xdg_toplevel` resize and `wl_pointer.set_cursor`; the combined run confirmed Wayland exited cleanly and Mesa then rendered through softpipe. AArch64 Wayland passed QEMU startup, presentation, teardown, keyboard, and the new serial mouse enter/motion/click smoke. The dedicated pointer smoke does not test cursor-surface requests or interactive resizing, and the normal profile still lacks a hardware pointer backend.

The 2026-11-29 follow-up rebuilt the Wayland ELF for AArch64 from the current source, regenerated and verified all 25 Limine image hashes, then passed the AArch64 QEMU Wayland acceptance with synchronized subsurface commit, stacking, positioning, multi-surface removal, popup teardown, frame/release, and a three-second post-pass fault window. On x86-64, the current Wayland source passed QMP pointer, keyboard, cursor, clipboard and drag-and-drop COPY/finish, popup dismissal, subsurface focus, `wp_viewporter` crop/scale, interactive move, and resize checks in a clean `-WaylandOnly` boot. An earlier combined `-RequireMesa` boot also passed Wayland before Mesa softpipe rendered and presented at 1280x800. Earlier combined boots intermittently faulted Mesa at `0x40000`, and one separate run timed out before the first Wayland frame. A first-frame trace confirmed that the compositor receives the commit, copies the SHM buffer, finishes rendering, and dispatches the frame callback. After removing that temporary trace and rebuilding the final image, three consecutive `scripts/run-wayland-qemu.ps1 -RequireMesa -WaitSeconds 120` runs passed both the full Wayland QMP smoke and Mesa EGL 1.5 softpipe presentation, with no repeated low-address fault. This recent series is good regression evidence, but it does not identify the original fault trigger or prove broad Wayland compatibility.

Runtime acceptance passed under QEMU on x86-64 and AArch64 using upstream `libwayland-server` and `libwayland-client`: the client discovers `wl_compositor`, `wl_subcompositor`, `wp_viewporter`, `wl_shm`, `wl_output`, `xdg_wm_base`, and `wl_seat`; verifies the advertised output mode; and completes xdg-shell toplevel configure/ack before presenting. The compositor retains a bounded snapshot for each of up to 16 surfaces, alpha-composites them in stacking order, and redraws after surface removal. The client presents two surfaces, verifies the overlay pixel, destroys the overlay, and verifies that the original surface is restored. It connects over pathname AF_UNIX, passes memfd buffers using `SCM_RIGHTS`, maps shared memory, and verifies the expected pixels on the authorized framebuffer. Buffer release and frame callbacks are also checked. Input regions now keep up to 64 rectangles, support rectangle subtraction, apply copied region state on surface commit, and constrain pointer hit testing; x86-64 QEMU moves through an excluded rectangle before entering the accepted area. On x86-64, QEMU QMP injects mouse motion/click and an `A` key press/release. The client confirms `wl_pointer.enter`, button/frame events, keyboard focus enter, receipt of the XKB v1 keymap descriptor, and evdev key 30 press/release through the compositor's polled OS input queue. It also exercises late keyboard-resource creation after pointer focus is already established and verifies that the new resource receives the current focus. The keymap smoke verifies expected text markers; it does not independently compile that keymap with libxkbcommon. The original shipped map was fixed US. Since 2026-12-02, Settings can switch between US and US-Dvorak; AArch64 QEMU verified the trusted session request, key-release ordering, and updated keymap event on an existing client. The x86-64 layout-switch runtime path is not yet verified. AArch64 turns PL011 serial text into keyboard events; the dedicated `-RequireInput` QEMU profile injects `A` and verifies `wl_keyboard` focus, keymap, press, and release. A separate `-RequirePointer` profile switches the PL011 receiver to Microsoft serial mouse packets and verifies `wl_pointer.enter`, motion, and left-button press/release through the real Wayland client. This tests the UART packet parser and software event path with injected bytes; it does not provide a physical mouse driver. Normal boot still has no USB/virtio/HID pointer backend or physical keyboard support. Both architectures passed the multi-surface scenario and seat negotiation. On 2026-11-29, AArch64 `-RequirePointer` passed serial mouse enter/motion/left-click plus surface, viewporter, popup teardown, and Mesa softpipe acceptance; the `-RequireInput` regression passed keyboard focus/keymap/press/release. The QEMU runners verify every Limine path digest before boot and reject kernel panics; AArch64 also waits three seconds after smoke completion to catch faults during process teardown. AArch64 has intermittently faulted in `aarch64_restore_frame` during Wayland smoke; the immediate rerun after the latest rebuild passed. Keep this return-path stability issue under observation. Run `scripts/run-wayland-qemu.ps1` and `scripts/run-aarch64-wayland-qemu.ps1`; their serial logs are written under `build/`. On x86-64, `scripts/run-wayland-qemu.ps1 -WaylandOnly` stages an image without the optional Mesa and SDL3 framebuffer demos so Wayland acceptance is isolated from those concurrent applications; this mode passed the full pointer, keyboard, multi-surface, and presentation smoke on 2026-11-29. On the same date, `scripts/run-wayland-qemu.ps1 -WaylandOnly -RequireDpdkEal -WaitSeconds 120` passed those Wayland checks and the DPDK EAL/lcore/worker/cleanup smoke together in one 4-vCPU boot using the Westmere CPU model; `scripts/run-wayland-qemu.ps1 -WaylandOnly -RequireDpdkEal -RequireCherryUsbPosix -WaitSeconds 120` also passed Wayland, DPDK EAL/lcore/worker/cleanup, and the CherryUSB POSIX OSAL runtime smoke together in one boot. The x86-64 mmap contention path now sleeps for one scheduler tick while a sibling thread owns the VM-change lease, preventing the busy-retry path from starving Wayland protocol work. The ordinary runner starts Wayland first and Mesa after the Wayland process group exits; `-RequireMesa` requires both acceptance markers from the same QEMU boot. `-MesaOnly` isolates Mesa without the Wayland or SDL3 demo modules.

On 2026-12-01, x86-64 `scripts/run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 90` passed the complete acceptance gate in QEMU: pointer and wheel delivery, clipboard and drag-and-drop FD transfer, xdg-activation token validation and focus transfer, popup dismissal, keyboard focus/keymap/A press+release, subsurface focus and composition, interactive move/resize, viewporter crop/scale, all eight surface transforms at two buffer scales, output enter/leave and preferred-state events, window geometry, xdg v5/v6/v7 state gating, decorations and close button, parent grouping, and minimize/restore. The keyboard smoke now integrates `poll()` with libwayland's `prepare_read` / `read_events` / `dispatch_pending` sequence instead of calling blocking `wl_display_dispatch()` after an external poll. The same full run passed again after removing temporary stage logging, then passed once more with `-PostPassSeconds 3`; no kernel panic appeared during the post-pass window. This verifies the configured x86-64 smoke surface, not broad Wayland protocol or application compatibility.

The AArch64 compositor and Welcome client rebuilt from the same source. `scripts/run-aarch64-wayland-qemu.ps1 -RequirePointer -WaitSeconds 120` passes serial mouse clipboard, DnD, and xdg-activation acceptance: two real clients transfer and verify clipboard bytes through `SCM_RIGHTS`, clear the selection, and restore source focus; the smoke first clicks the source to obtain a fresh input serial, then moves to the receiver and back. The guest also performs a left-button cross-window drag, transfers and reads the COPY payload through the data-offer FD, and rejects activation app-ID mismatch and token replay while applying a valid token when its target maps. The AArch64 pointer listener records the button serial used for clipboard selection, `start_drag`, and activation-token requests. The clipboard consumer uses the AArch64 keyboard callbacks; the first attempt had incorrectly attached the x86-only listener and aborted on the keymap event. The corrected profile passed all acceptance markers and its post-pass no-fault window. One earlier boot in this run sequence faulted the concurrently launched Mesa EL0 process before pointer testing; the completed acceptance boot subsequently rendered and exited Mesa without a fault. The x86-64 `-WaylandOnly` profile was rerun after these shared changes and passed. These results cover configured smoke paths, not broad Wayland protocol or application compatibility.

2026-12-02 follow-up: Clipboard Example now keeps its ordinary wl_data_source active after a client reads it and serves subsequent readers until the selection is replaced or cleared. This avoids a first-reader race where another client could consume the demo payload before Settings. The AArch64 `-AppLaunchOnly` QEMU acceptance passed with exact-text receipt in Settings, explicit Settings clearing, regular/primary control-protocol transfer and clear, workspace movement, US-to-Dvorak keymap delivery, and Dock activation. The isolated `-KeyboardLayoutOnly` profile also passed. The x86-64 `-AppLaunchOnly` QEMU acceptance passed after the script explicitly cleared the received selection before running the regular/primary control-protocol roundtrip; it also verified the no-capability app and Dock activation. These runs validate the configured paths rather than broad Wayland compatibility.

2026-12-02 x86-64 clipboard follow-up: Settings now retries up to three times when an external clipboard offer produces no bytes. The earlier failed x86-64 log predates the retry-enabled ELF build and did not exercise this change. The refreshed framebuffer/compositor and Welcome ELFs were packaged for both architectures; the full Limine configs verified 34 x86-64 and 27 AArch64 boot paths, and the AppLaunchOnly runners staged their profile images and verified 32 and 29 paths respectively. Both refreshed QEMU AppLaunchOnly profiles then passed: each received the ordinary clipboard payload, cleared regular/primary selections, switched to US-Dvorak and received event 2, moved a window to another workspace, and relaunched Clipboard Example from the Dock. These checks cover the configured QEMU paths, not general Wayland or hardware compatibility.

2026-12-04 follow-up: The final x86-64 `-AppLaunchOnly` run passed Compose input, Dock and application launch/dismissal, clipboard regular/primary transfer and clearing, Settings workspace movement, US-to-Dvorak keymap delivery to an existing client, and Force Quit of the multi-connection Clipboard Example with surface reclamation. The full `-WaylandOnly -WaitSeconds 240 -PostPassSeconds 3` run also passed on the no-probe x86-64 build, including the xdg ping/pong unresponsive timeout, pointer/keyboard/text-input, drag-and-drop, decorations, touch shell, window grouping, minimize/restore, and the post-pass fault window. Intermittent hangs were traced to `linux_x86_64_poll_core` taking the global VFS lock before the process descriptor-table lock while sibling descriptor syscalls used the reverse order. Poll only needs the process lock to snapshot and retain its descriptors, so the redundant VFS lock was removed. The final x86-64 full Wayland and AppLaunch QEMU runs passed after the fix. AArch64 compositor, Welcome, and input-method ELFs were rebuilt, and `-RequirePointer -WaitSeconds 240` passed the serial-mouse, cursor, relative-pointer, constraints, drag-and-drop, clipboard, primary-selection, activation, ping-timeout, and teardown checks. These results validate the configured QEMU scenarios, not broad Wayland application compatibility or physical input hardware.

This is a working, bounded framebuffer compositor bring-up, not general desktop compatibility. It advertises `wl_compositor` v7 (including `wl_surface` v2 buffer transform, v3 buffer scale, v4 `damage_buffer`, v5 `offset`, v6 preferred buffer scale/transform events, and v7 per-commit `get_release`), `wl_subcompositor` v1, `wp_viewporter` v1, `wl_shm`, `wl_output` v4 (scale, stable `OS-1` name and framebuffer description), `xdg_wm_base` v7 (including reactive popup positioners, acknowledged popup reposition, toplevel configure bounds, and advertised window-manager capabilities), `wl_seat` v8, `wl_data_device_manager` v3, and `zxdg_decoration_manager_v1` v1. x86-64 pointer and keyboard events are end-to-end verified through QEMU injection and the polled i8042 queue. The xdg-shell server sends `xdg_wm_base.ping` every 15 seconds and posts the protocol `unresponsive` error after 60 seconds without the matching pong. On 2026-12-02, x86-64 `-WaylandOnly` and AArch64 `-RequirePointer` QEMU acceptance verified a valid pong, a later ping after that pong, the `unresponsive` error after withholding the next pong, and continued heartbeats for a responsive client. The x86-64 and AArch64 acceptance runners now default to a 240-second wait for this timeout check. The compositor has built-in US and US-Dvorak XKB v1 maps; Settings selects a session layout through the trusted Desktop Session endpoint, and changes are broadcast to existing wl_keyboard resources. On 2026-12-02, AArch64 `-KeyboardLayoutOnly` QEMU acceptance passed, including the initial US keymap, switching after key release, and the Dvorak keymap event on the existing Settings client. x86-64 layout switching was runtime-verified in the 2026-12-04 AppLaunchOnly acceptance, including keymap delivery to an existing client. Arbitrary XKB rules, more layouts, persistence, LED state, and hardware key repeat are not implemented; left/right Super keys map to Super_L/Super_R and the compositor reports XKB Mod4. The compositor now exposes basic `wl_touch` v1 down/motion/up/frame/cancel delivery for up to 16 authorized contact IDs, hit-tests the initial surface, keeps that target for the contact lifetime, raises and focuses mapped app windows on down, and cancels contacts on input reset, surface destruction, modal blocking, minimize, or workspace switch. Input injection remains gated by the kernel's `CAP_INPUT` device-source authorization. The x86-64 CherryUSB HID path now parses bounded Touch Screen/Touch Pad Report Protocol collections with up to 16 fixed finger slots, Tip Switch and absolute X/Y; coordinates are normalized by each axis logical range. Physical touchscreen verification remains outstanding. Touch routes OS-owned Dock activation, launcher selection, workspace switching, window-menu actions, and server-decoration focus/close through the compositor shell; title-bar drag moves windows and resize-border drag applies the xdg configure and size-limit flow. On 2026-12-02, x86-64 `-WaylandOnly` QEMU acceptance added a protocol-client `wl_touch` smoke: it sends normalized synthetic contacts through the compositor input-timer dispatch and verifies two concurrent contact IDs, down/motion/up ordering and frames, delivery to the original surface after motion leaves it, and `cancel` on input reset. This validates compositor protocol delivery; it does not validate the USB HID-to-kernel `CAP_INPUT` path or physical touch hardware. As of 2026-12-03, touch window-menu maximize/restore is runtime-verified by the full x86-64 and AArch64 QEMU profiles; physical USB/HID touch shell behavior remains runtime-unverified. Touch move/resize and launcher-row selection are covered by synthetic QEMU smoke below. The launcher-row smoke verifies contact hit-test, same-row release selection, menu dismissal, and activation-queue stability. Its protocol-only profile does not carry the App Manager endpoint, so it does not launch an application. AArch64 uses PL011 serial text input for keyboard events; `-RequireInput` verifies `wl_keyboard` press/release. Its `-RequirePointer` smoke verifies the PL011 Microsoft serial mouse packet parser and `wl_pointer.enter`/motion/left-click path with injected serial bytes. The normal profile still has no hardware pointer backend or physical keyboard. `wl_surface.set_opaque_region` stores a copied, bounded 64-rectangle region and applies it on commit; ARGB pixels in the declared region bypass alpha blending. On 2026-12-02, x86-64 `-WaylandOnly` and AArch64 `-RequirePointer` QEMU compositor acceptance verifies partial-alpha blending outside a declared 16×16 opaque region, forced opacity inside it, and that setting or clearing the region takes effect only after the next surface commit. This is framebuffer compositor evidence, not physical display or GPU validation. xdg-shell sends configure/ack state transitions for maximize/restore and fullscreen/restore, tested by the real libwayland client on x86-64 and AArch64 QEMU. Popup creation uses positioner size, anchor rectangle, anchor/gravity, offset, and slide constraints; both architectures verify popup geometry, shared-memory buffer presentation, buffer release, and frame callback. Parent surface teardown sends `popup_done` and destroys its child popup resources, verified on both architectures. On x86-64, the compositor validates an explicit popup grab against the latest pointer-press serial and dismisses the popup after an outside click; QMP injects and verifies that path. AArch64 serial pointer smoke covers enter, motion, and button routing; interactive popup-grab runtime behavior remains unverified there. Suggested surface dimensions are bounded by the compositor's 640x480 limit. Popup constraint adjustment now follows xdg-shell precedence per axis: flip anchor/gravity only when the flipped result fits, then slide, then resize to the output bounds; the x86-64 and AArch64 QEMU popup smoke both verify a right-edge flip and bottom-edge resize in one configure (using each output's dimensions). Both architecture acceptance runs passed on 2026-11-29, with no AArch64 panic in the latest run. xdg_toplevel move validates the requesting client, seat, pointer-focus surface, and one-use button serial; x86-64 QMP drag moves the window while the button is held, clamps it to the output, and verifies the changed position. Interactive resize applies xdg_toplevel edge selection and min/max size limits; x86-64 QMP now verifies a top-left drag, `600x450` configure, resized SHM commit, anchored opposite corner, frame callback, and buffer release. AArch64 compiles the resize protocol path; its pointer smoke covers basic enter, motion, and click, but not interactive resizing. The compositor negotiates `zxdg_toplevel_decoration_v1` modes and draws server-side titlebars with compositor-owned drag, close, and resize-border controls; the resize border uses the existing xdg configure flow and client min/max limits. Both x86-64 and AArch64 QEMU negotiate server-side and client-side decoration modes, verify the rendered close control and its hit-test target, then confirm decoration destruction takes effect on the next wl_surface commit. On x86-64, QMP clicks the actual OS-drawn close control and the client receives xdg_toplevel.close. `xdg_toplevel.set_parent` tracks mapped parent/child toplevels, rejects self/descendant cycles, reparents children when a parent unmaps or is destroyed, and orders child windows above their ancestors. x86-64 and AArch64 QEMU runtime smoke verifies root grouping, stack order, child-over-parent pixels, and reparenting after both unmap and role destruction; cycle rejection still has build evidence only. `xdg_toplevel.set_minimized` hides the window and transfers keyboard focus; the Dock and task-switcher activation paths clear the minimized state. x86-64 and AArch64 QEMU runtime smoke verifies rendered-frame removal, hit-test/output exclusion, focus transfer, and restoration through the task-switcher cycle. x86-64 QMP and AArch64 PL011 keyboard plus auxiliary-PL011 mouse acceptance verify minimization from the OS menu and restoration by clicking the Dock; AArch64 physical-keyboard switcher behavior remains unverified. The OS-owned Alt+Tab task switcher renders the visible window list and current focus while cycling, then dismisses when the last Alt key is released. x86-64 QMP acceptance has passed three focus cycles across two clients plus Alt-release dismissal; AArch64 QEMU runtime acceptance now passes three PL011 focus cycles across two clients plus Alt-release dismissal. Physical-keyboard behavior remains unverified. `xdg_toplevel.show_window_menu` opens an OS-owned maximize/restore, minimize, and close menu with input-serial validation plus mouse and keyboard navigation. The x86-64 QMP profile and AArch64 PL011 keyboard/auxiliary-PL011 mouse profile verify opening the menu, maximizing/restoring, minimizing, and restoring the Welcome window from the Dock. Other role requests remain minimal or ignored. Ordinary desktop applications may require these behaviors. Wayland 1.26 signal event sources use `signalfd`; on 2026-12-03, x86-64 `-WaylandOnly` and AArch64 `-RequirePointer` QEMU acceptance used `wl_event_loop_add_signal()` to block `SIGUSR1`, queue it to the process, dispatch its signalfd event through the real libwayland event loop, run the callback once, and restore the previous signal mask. Asynchronous signal handlers/default actions, signals to other processes, real-time signal queues, and `ppoll` temporary masks remain unsupported. Epoll supports level-triggered, edge-triggered, and one-shot delivery for its bounded 32-watch socket/eventfd set; pending edge events remain queued until returned, one-shot watches rearm on `MOD`, and generation tags reject stale concurrent control results. This remains a poll-based readiness implementation, and edge/one-shot runtime acceptance is not recorded yet. Timerfd resolution is quantized to the kernel's 10 ms tick. The persistent compositor now draws a bottom OS Dock with open-window labels from xdg_toplevel title/app_id; x86-64 clicks raise and focus the selected window, while AArch64 auxiliary-PL011 pointer input has passed the dedicated socket-backed QEMU smoke; physical devices and QEMU `msmouse` event injection remain unverified. Both architectures now have full-boot QEMU captures with the persistent `--server` compositor and separate welcome client connected; the captures show the bottom Dock and its `Welcome to your OS` label. The standard protocol smoke still excludes that entry. A new `scripts/run-wayland-qemu.ps1 -DockOnly` session acceptance starts two independent, least-authority Welcome clients, waits until both windows map, reads which Dock item is focused, then injects a QMP click on the other item. It requires the compositor activation marker and the target client's `wl_keyboard.enter` marker; this passed on 2026-11-29 and verifies a real focus switch between two client windows. AArch64 now has an optional second-PL011 serial-mouse path for the normal profile; its dedicated QEMU smoke passed using injected serial packets, while QEMU `msmouse` event injection and USB/virtio/HID input remain unverified. The Dock switches open windows. The Welcome Launch control and OS-owned APPS menu can each select either static boot-catalog entry through App Manager. The x86-64 -AppLaunchOnly QEMU profile verifies mouse launch, keyboard launch through Super+Space/Down/Down/Enter, Escape dismissal, and successful App Manager replies; AArch64 has build evidence for the menu but no interactive runtime acceptance yet. General installed-app launching and package installation remain unavailable. Full Wayland protocol and desktop application compatibility remain incomplete. SDL3 continues to use the OS framebuffer backend; x86-64 QEMU's isolated `-SdlOnly` profile verifies that its Linux SDL3 demo launches, draws and presents a 1280x800 framebuffer, and exits with status 0. Mesa EGL softpipe has passed on AArch64 in two consecutive `-RequireMesa` QEMU runs, including clean process exit and the post-exit fault window. x86-64 Mesa-only acceptance passed on 2026-11-29 using `scripts/run-wayland-qemu.ps1 -MesaOnly`; the same-day `-RequireMesa` run then passed Wayland and Mesa in one boot after the kernel waited for the Wayland process group to exit and release the framebuffer before launching Mesa. This validates sequential smoke operation, not concurrent independent framebuffer clients; if Wayland remains active for 15 seconds, the kernel starts no other framebuffer demo and continues boot smoke; the QEMU runner also requires an unprivileged COM2 OUT probe to fault at RIP 0x400006 and its user group to quiesce.

The compositor now advertises `zxdg_output_manager_v1` v3 for its framebuffer output. Each logical-output object reports position `(0, 0)`, the framebuffer's logical dimensions, the stable name `OS-1`, and its description. Output-resource teardown destroys associated logical-output objects; the global table is capped at 16 objects and each client is capped at 8. The build script generates and links the protocol code for x86-64 and AArch64. The compositor/client ELF builds now pass on both architectures; runtime behavior has not been exercised.

The x86-64 input stack probes the PS/2 auxiliary device for IntelliMouse wheel mode and then probes IntelliMouse Explorer mode (sample rates 200/200/80) for side buttons. Bounded four-byte packets report signed 4-bit wheel detents, Explorer's extended 6-bit vertical/horizontal wheel modes, and side/extra button transitions through the Linux display input extension; the Wayland compositor maps those buttons to Linux `BTN_SIDE`/`BTN_EXTRA` and accepts the extended axis range. The compositor advertises `wl_seat` v8 and sends `wl_pointer.axis_source(WHEEL)`, continuous axis values, high-resolution `axis_value120` units, and a versioned frame; clients on versions 5–7 receive the correctly ordered `axis_discrete` event instead. The full x86-64 `-WaylandOnly` QEMU acceptance injects vertical wheel-up, both Explorer side buttons, and left/right horizontal wheel events through QMP and the emulated PS/2 device; a v8 client verifies `axis_value120`, while a concurrently bound v5 client verifies discrete vertical/horizontal events, their required axis-event ordering, and that v5 receives no v8-only events. AArch64 passes the dedicated primary-PL011 serial mouse smoke for basic `wl_pointer` motion and click, while the auxiliary-PL011 path has a socket-backed QEMU smoke; its serial protocol has no wheel or side-button support. QEMU `msmouse` event injection and physical input remain unverified. The CherryUSB EHCI HID path is documented below and compiled, but runtime USB acceptance remains outstanding; there is still no virtio pointer backend.

On 2026-12-01, the x86-64 built-in CherryUSB EHCI service gained a compiled USB HID Boot Keyboard/Mouse path. Its `CAP_INPUT` right is currently granted only by the `cherryusb-host` manifest's exact EHCI PCI class match; the kernel rechecks the live PCI identity and accepts only bounded, validated input-event batches. The one-shot OSAL delegation gives the EHCI hub worker only the controller, DMA, broker, and input-source capabilities it needs. A driver holding this right can submit global keyboard and pointer events, so it represents a trusted input source and must not be granted to general third-party drivers. The CherryUSB service linked successfully, and the modified kernel objects compiled for x86-64 and AArch64. That entry recorded the initial Boot-only implementation. A subsequent bounded HID Report Protocol parser now prefers Report Protocol on Boot-capable keyboard/mouse interfaces when the layout parses (falling back to Boot otherwise), and handles common Keyboard/Mouse Application collections on non-Boot interfaces: keyboard variable and array inputs (including ErrorRollOver), report IDs, five mouse buttons, relative X/Y, vertical wheel, and Consumer-page AC Pan horizontal wheel. It also handles Touch Screen/Touch Pad collections with up to 16 fixed finger slots, Tip Switch, and absolute X/Y normalized from descriptor logical ranges. It caps descriptors at 2 KiB, endpoint reports at 64 bytes, mapped fields at 96, and explicit local usages at 32; malformed, oversized, or incomplete digitizer layouts fail closed, while absolute pointer axes and unsupported vendor layouts do not become input. The updated CherryUSB service and x86-64/AArch64 Wayland compositor builds pass. The initial opt-in AArch64 USB QEMU run reached EHCI register reads but failed before HID enumeration. On 2026-12-03, root-hub no-data requests were fixed to accept a null buffer, port indices are validated before MMIO access, and EHCI change flags are cleared without acknowledging unrelated pending changes. The latest QEMU run now clears the connection-change bit, completes the port reset, and reports a connected high-speed device, but stops during enumeration before the first EP0 descriptor transfer; Wayland key delivery still fails and no USB acceptance has passed. The captured 2026-12-02 22:33 log ends after HCCPARAMS and lacks the following EHCI port summary, so it does not establish that HCD initialization returned. Physical-device runtime remains unverified. AArch64 now has SMMUv3-backed PCI DMA isolation, `CAP_INPUT` identity checks, and manifest PCI INTx routing through the validated DTB host interrupt map and GIC SPI table; PCI INTx stays masked until the derived IRQ capability is bound, and is masked again on revoke. An AArch64 Ring 3 CherryUSB EHCI build now uses a manifest-derived PCI INTx capability. Set OS_AARCH64_CHERRYUSB=1 when building to include the driver and manifest in Limine startup; the AArch64 QEMU runner then attaches an EHCI controller plus USB keyboard and mouse. The full AArch64 build with OS_AARCH64_CHERRYUSB=1 passed and verified 29 Limine paths on 2026-12-02; the latest QEMU USB run reaches root-port reset and device detection, but enumeration stops before EP0 descriptor transfer and HID input delivery; no QEMU USB acceptance has passed and physical USB remains unverified. A follow-up scans and requeues pending root-port CSC bits after EHCI startup, merges simultaneous port changes before waking the hub worker (avoiding overflow of its seven-message queue), and clears the software root-hub bitmap after taking a protected snapshot. The 16-bit root-hub bitmap supports up to 15 ports. Both architecture drivers and full images build successfully (34/29 Limine paths verified); A follow-up now snapshots HCSPARAMS once, validates CAPLENGTH alignment and the required port-routing register length before deriving HCOR, and fixes variadic argument types in the register summary. The x86-64 and AArch64 CherryUSB driver targets built successfully; their new ELFs were staged into the two ESP trees, and Limine hashes were regenerated and verified for 34/29 paths. Post-change USB runtime acceptance is still pending.

On 2026-12-01, the compositor added zwp_relative_pointer_manager_v1 v1 for applications that need unclipped relative motion. Creation is limited to a wl_pointer owned by the same client, with a total quota of 64 objects and 8 per client. It emits monotonic microsecond timestamps while the client has pointer focus, an implicit button grab, or an active app drag; the accelerated delta follows the system pointer-speed setting, while the unaccelerated delta preserves the original input motion. System Dock/window-menu input is consumed and not forwarded. Destroying the wl_pointer also destroys dependent relative-pointer resources. On 2026-12-03, the full x86-64 `-WaylandOnly` QEMU profile injected four 1px motions under a test-set 125% speed and checked the client-observed Wayland payload: accelerated totals were 5px, raw totals 4px, with four events retained. This also exercises fractional remainder carry through the actual protocol event path; it does not measure physical mouse acceleration.

The compositor now also exposes zwp_pointer_constraints_v1 v1 lock/confine. Each surface may have one constraint at a time; the compositor caps resources at 64 total and 8 per client, and requires the client to own the referenced wl_surface and wl_pointer. The active area is the intersection of the requested region, the surface input region, and surface bounds. Locking suppresses wl_pointer.motion while preserving relative motion; confinement clamps the cursor to the effective area. Region and cursor-position-hint changes take effect on the next wl_surface.commit. Focus loss sends unlocked/unconfined, and oneshot constraints become defunct after deactivation. Ctrl+Alt+Esc forcibly deactivates a constraint and prevents immediate reactivation while focus remains on that surface. The x86-64 `-WaylandOnly` QEMU profile passed lock activation, committed-hint unlock warp, no fabricated relative motion, and accelerated/raw relative-pointer payload verification on 2026-12-03; AArch64 build evidence exists, but no constraint runtime acceptance.

The compositor also exposes zwp_keyboard_shortcuts_inhibit_manager_v1 v1. It allows one inhibitor per surface/seat, caps resources at 64 total and 8 per client, and requires the wl_surface and wl_seat to belong to the requesting client and compositor. The inhibitor sends active while its surface has keyboard focus and deactivates silently on focus loss. While active, Alt+Tab, Alt+F4, Dock, and window-management shortcuts are forwarded to the application as ordinary key events. Ctrl+Alt+Esc remains reserved for recovery: it sends inactive and prevents the existing inhibitor from reactivating until focus leaves that surface. An inhibitor requested while the Dock or a window menu is already open stays inactive; destroying its surface or seat removes the resource. On 2026-12-03, x86-64 `-WaylandOnly` and AArch64 `-RequireInput` QEMU runtime acceptance passed with a real Wayland client, covering active/inactive events, Meta+Space delivery, forced release via Ctrl+Alt+Esc, restoration of the Dock shortcut, silent deactivation on focus loss, and reactivation after focus returns.

The compositor now exposes xdg_toplevel_icon_manager_v1 v1 and sends preferred icon sizes of 24, 48, and 64 pixels. It accepts square wl_shm ARGB8888/XRGB8888 buffers with positive scale, caps each icon at 8 variants and 65,536 retained pixels, caps a buffer edge at 256 pixels, and caps icon resources at 64 total/8 per client. Buffer pixels are copied into compositor-owned memory; the source wl_buffer is monitored and early destruction while its icon object remains alive raises the protocol no_buffer error. set_icon state is applied on the next wl_surface.commit and the selected image is scaled into the Dock window item. Icon objects become immutable after assignment, and destroying an icon object does not clear images already copied to surfaces. set_name is accepted, but icon-theme name lookup is not implemented; name-only icons therefore fall back to the default. On 2026-12-03, x86-64 `-WaylandOnly` and AArch64 `-RequireInput` QEMU runtime acceptance passed. A real client checked the preferred-size events, 24×1/48×2 scale variant selection, pending versus committed icon state, snapshot retention after icon-object destruction, and reset through `set_icon(NULL)`. The smoke temporarily enables the Dock and checks the scaled icon's center pixel in the scene and framebuffer, confirms it remains visible after destroying the icon proxy, and confirms it disappears after clearing the icon. Separate clients on both ISAs also verified `invalid_buffer` for a non-square image and `no_buffer` when the wl_buffer is destroyed before its icon object.

The core `wl_data_device_manager` v3 path supports data-source MIME offers, focus-scoped recent-input-serial validation for setting a selection, focus-scoped selection delivery, `selection(NULL)` on focus loss or selection clear, receive-FD forwarding through `wl_data_source.send`, cancellation, and bounded resource cleanup. On x86-64 QEMU, two real libwayland clients use QMP to move keyboard focus to the receiving client, transfer and verify clipboard bytes through `SCM_RIGHTS` using a memfd, clear the selection, and restore focus; the full `-WaylandOnly` acceptance including the existing popup, keyboard, subsurface, viewporter, move, resize, and wheel checks passed on 2026-11-29. On 2026-12-01, AArch64 `-RequirePointer` also verified this flow using serial-mouse focus moves and clicks, including the input-serial-authorized selection, byte transfer, selection clear, and focus restoration. The compositor now implements core `wl_data_device.start_drag` handling: it validates an active implicit pointer grab and its serial, keeps pointer focus on the grab surface until release, validates surface roles, sends drag enter/motion/leave/drop events, tracks accepted MIME types, permits pre-drop data inspection, forwards receive FDs, negotiates COPY/MOVE/ASK actions, handles finish/cancel, and displays an optional drag icon above normal surfaces. It also preserves the legacy v1/v2 rule that `accept` feedback does not gate physical drop success. On 2026-11-29, x86-64 QEMU full Wayland acceptance verified a real QMP drag gesture through enter/motion/drop, COPY negotiation, memfd payload transfer, `wl_data_offer.finish`, and source `dnd_finished`. At that point, pointer-driven drag-and-drop had runtime acceptance only on x86-64; AArch64 support and its serial-pointer acceptance are recorded under the 2026-12-01 Wayland update below. The staged `ext_data_control_v1` clipboard-manager protocol now has source, device and offer handling for regular and primary selections, including receive-FD forwarding. The compositor advertises and binds this global only for clients whose App Manager-resolved static catalog entry has `OS_APP_CAPABILITY_DESKTOP_CONTROL`; source creation, device creation and selection writes check the capability again. Control devices can observe selections without keyboard focus and set or clear them without input serials, while ordinary `wl_data_device` access remains focus-scoped. On 2026-12-02, x86-64 `-WaylandOnly` and AArch64 `-RequirePointer` QEMU acceptance verified that the compositor's unregistered embedded smoke client does not receive the privileged global. On 2026-12-02, x86-64 and AArch64 `-AppLaunchOnly` QEMU runs launched System Settings through App Manager and verified that the catalog-authorized client sees and binds the filtered global, creates and advertises a MIME data source, creates a control device, and receives the initial regular and primary selection events. Settings exposes Clear (`set_selection(NULL)` and `set_primary_selection(NULL)` without an input serial) and Test actions. Test refuses to run if either selection is already nonempty; with both empty, it installs separate temporary text sources as the regular and primary selections, receives each payload through its `ext_data_control_offer_v1` FD, checks the exact bytes, then clears both selections and destroys the temporary sources. Both architecture runs passed this sequence. Linux `write` now permits writes through writable anonymous memfd descriptors even for read-only-VFS apps, while writes to ordinary files still require `THREAD_LINUX_VFS_WRITE`; this lets a sandboxed clipboard manager transfer data without persistent filesystem write access. These runs validate the authorized client self-transfer from an empty state. On 2026-12-02, x86-64 `-AppLaunchOnly` also launched a capability-zero Linux/Wayland Clipboard Example, confirmed it did not receive the privileged global, and verified that after real keyboard input it published ordinary `wl_data_device` text which Settings received through `ext_data_control_v1` and byte-checked; the provider cleared its consumed selection. This cross-client payload path has x86-64 QEMU runtime acceptance. On 2026-12-02, AArch64 `-AppLaunchOnly` QEMU acceptance also passed this cross-client transfer using PL011 keyboard input; the script restores Settings focus with Alt+Tab before its workspace and self-transfer checks. Replacing nonempty selections and running the Settings self-test over an already nonempty selection remain unverified. Linux `pipe`/`pipe2` now create bounded local endpoints on x86-64 and AArch64 with directional read/write access, nonblocking mode, close-on-exec, poll/epoll readiness, `fstat`/`statx` FIFO metadata, `lseek` as `ESPIPE`, and EOF/`EPIPE` propagation; this implementation has not yet received runtime acceptance.

`wl_subcompositor` v1 provides `wl_subsurface` parent/child roles with relative positioning, above/below stacking, hit testing, parent-destruction cleanup, and synchronized child commits held until the parent commits. The real libwayland client checks that synchronized child buffer/frame events remain pending, then verifies the applied pixels, both stacking orders, repositioning, and cleanup on x86-64 and AArch64 QEMU. x86-64 QMP also moves the pointer onto the child surface and confirms pointer focus follows the child while keyboard focus remains with the root surface. Desynchronized subsurface commits and deeper nested trees compile and render through the same path; the acceptance currently exercises one child level and synchronized mode.

`wl_subcompositor` v1 provides `wl_subsurface` parent/child roles with relative positioning, above/below stacking, hit testing, parent-destruction cleanup, and synchronized child commits held until the parent commits. The real libwayland client checks that synchronized child buffer/frame events remain pending, then verifies the applied pixels, both stacking orders, repositioning, and cleanup on x86-64 and AArch64 QEMU. x86-64 QMP also moves the pointer onto the child surface and confirms pointer focus follows the child while keyboard focus remains with the root surface. Desynchronized subsurface commits and deeper nested trees compile and render through the same path; the acceptance currently exercises one child level and synchronized mode.

`wp_viewporter` v1 associates one viewport with a `wl_surface`, keeps crop and destination changes pending until that surface commits, validates the crop against the attached SHM buffer, and scales the selected fixed-point source rectangle into the surface's destination extent during composition. Both x86-64 and AArch64 QEMU run the upstream libwayland client through a 16x8 crop scaled to 48x24, check edge pixels and buffer/frame completion, unset the viewport to restore the full 64x32 buffer on a commit without reattaching, and destroy the viewport before a further surface commit. The surface path applies all eight buffer transforms and positive integer buffer scales at commit, validates scaled dimensions and viewport source bounds in post-transform logical coordinates, and honors v1–v4 legacy `wl_surface.attach` offsets plus v5 `wl_surface.offset`; subsurfaces ignore offsets, cursor offsets adjust the hotspot, and drag-icon offsets move the icon relative to the pointer. Per-buffer dimensions are capped at 2560x1920. `get_release` holds up to 16 pending callbacks per surface, requires a non-NULL buffer attached in the same commit, and completes callbacks after the server snapshots and releases that buffer. `wl_surface.frame` queues up to 16 callbacks, completes them in request order on the next applied commit, and destroys them safely if the surface disappears. `wl_surface.enter/leave` tracks a single output as surfaces map, move across output bounds, or lose their `wl_output` resource; v6 surfaces receive the fixed scale-1/normal-transform preference on enter. `damage_buffer` is accepted because the compositor redraws the complete scene on each commit. Both x86-64 and AArch64 QEMU verify all eight transforms at buffer scales 1 and 2, commit-time state application, buffer release/frame callback completion, multiple frame callbacks completing in request order on one commit, offsets, and output enter/leave/preference behavior.

`wl_pointer.set_cursor` now binds a cursor-role surface to the current pointer focus only when the caller owns that focus and supplies the most recent enter serial. Cursor ARGB buffers are alpha-composited above application surfaces, excluded from hit testing and regular surface probes, and removed from display on hide/focus loss. The x86-64 QMP client smoke checks the enter-serial request, rendered hotspot pixel, buffer release, hide request and surface cleanup. AArch64 `-RequirePointer` now verifies `wl_pointer.set_cursor` with a real enter serial, ARGB cursor buffer release and rendered pixel, then hides and destroys the cursor surface.

The Linux ABI has bounded in-kernel `AF_UNIX/SOCK_STREAM` support with `socketpair` and pathname-based `bind`/`connect`/`listen`/`accept`/`accept4`, bounded connection queues and receive rings, `read`/`write`, `sendto`/`recvfrom`, readiness polling, nonblocking mode, `SO_PEERCRED` for local sockets, and close/dup cleanup. `fcntl(F_DUPFD)` and `fcntl(F_DUPFD_CLOEXEC)` can duplicate socket descriptors. Both x86-64 and AArch64 dispatch `sendmsg`/`recvmsg` through the shared 64-bit message implementation; it uses the local socket ring and accepts Wayland's `MSG_DONTWAIT`/`MSG_NOSIGNAL` flags. `SCM_RIGHTS` queues retained VFS file references at their stream-byte offset, installs received file descriptors under the architecture's fd-table lock, supports `MSG_CMSG_CLOEXEC`, and closes rights discarded by plain reads or control-buffer truncation. A transfer batch is limited to 16 descriptors; directory and socket descriptors are rejected. Both architectures implement `memfd_create` with `MFD_CLOEXEC`, anonymous read/write file semantics, `ftruncate`, fd duplication, and `SCM_RIGHTS` transfer; each memfd is capped at 64 MiB. Memfd bytes now reside in user-allocator physical pages, and VFS can export page frames while the file is retained; both VMM backends can map a noncontiguous page list as externally owned user pages. x86-64 and AArch64 file-backed `MAP_SHARED` now map those memfd pages directly, preserve the file reference until exact-range `munmap` or process/exec cleanup, and reject shared mapping replacement and `mremap`. `MFD_ALLOW_SEALING` and seals are absent. Runtime behavior for the Wayland socket/rights/shared-memory path is covered by the QEMU Wayland acceptance commands above. Receive sets `MSG_CTRUNC` when its control buffer or descriptor table cannot accept all rights. Abstract socket names, filesystem socket nodes, and permission checks are absent; the pathname registry is a fixed-size kernel namespace. Blocking I/O uses scheduler semaphores and tracks in-flight socket references for thread-exit cleanup.

AArch64 now also implements Linux set_tid_address (syscall 96), validating the aligned writable TID word and recording it for the existing exit-time clear-and-futex-wake path. The syscall source compiles for x86-64 and AArch64; this new AArch64 entry has no runtime acceptance yet.


On 2026-11-29, `xdg_surface.set_window_geometry` became double-buffered compositor state. Its effective rectangle is clamped to the mapped surface/subsurface tree, and unset geometry follows that tree as it changes; explicit geometry remains stable until the client commits another request. The compositor preserves the window's global origin when the geometry origin changes and uses the effective rectangle for server decorations, pointer hit testing, move/resize bounds and configure sizes, popup anchor/configure coordinates, and Desktop Session window records. It advertises xdg-shell v5, retains positioner state for reactive popups, sends reactive/reposition configure events in protocol order, applies popup geometry only after the acknowledged surface commit, accepts acknowledgements for outstanding configure serials, reports output work-area bounds excluding the Dock, and advertises the implemented window-menu/maximize/fullscreen/minimize capabilities. Nested popups follow parent popup repositioning and toplevel move/resize. Retained client surface snapshots share a compositor-wide 16M-pixel budget with accounting on replacement and teardown. The x86-64 and AArch64 Wayland compositor and Welcome ELFs build, and the refreshed boot images verify all 31 and 25 Limine hashes. On 2026-11-30, x86-64 and AArch64 QEMU verified xdg_surface.set_window_geometry pending-state atomicity, commit application, and global-origin preservation across two successive geometry changes. The x86-64 and AArch64 smoke also moves a live child subsurface beyond the parent top-left bounds, verifies that implicit window geometry expands to include it, checks child-versus-parent hit testing, and confirms that destroying the child restores parent-only geometry without moving the window origin. Deeper nested trees and geometry interaction with server decorations, popup placement and Dock records still need focused runtime acceptance; broader parent-child and reactive-popup interactions also need more coverage.

On 2026-11-30, xdg-shell advertisement was raised from v5 to v7. Configure state arrays are gated by the version each client actually bound: v6 clients receive `suspended` while a minimized window is not repainted, and v7 clients receive all four constrained-edge states while a window is maximized or fullscreen. Minimize and restore transitions now send configure events so clients can update their repaint and resize behavior. The x86-64 and AArch64 builds both pass; refreshed boot images verify 31 and 25 Limine paths. QEMU smoke on both ISAs now binds v7 and asserts all four constrained-edge states for maximize/fullscreen plus `suspended` on minimize. Separate v5 and v6 clients verify the gates: v5 receives no suspended state, v6 receives it, and neither receives the v7 constrained-edge states. The v7 client also consumes `configure_bounds` and `wm_capabilities`. An AArch64 QEMU run exposed an exception at `aarch64_restore_frame`; address mapping placed it in the SPSR restore window, so the return path now masks asynchronous DAIF exceptions until `eret`. The subsequent AArch64 QEMU run passed, including the Mesa softpipe exit path. The Wayland server and desktop still have broader protocol, device-input, window-management, and application-launch gaps.

On 2026-11-30, the x86-64 `scripts/run-wayland-qemu.ps1 -AltF4Only -WaitSeconds 180` profile passed. QMP selects the secondary Dock window and sends Alt+F4; the client logs its `xdg_toplevel.close` callback, exits, and destroys its surface. The compositor then focuses the highest-stacking remaining non-minimized top-level window; the primary client receives a second keyboard-enter event and confirms the Desktop Session catalog now has one window. The AArch64 `scripts/run-aarch64-wayland-qemu.ps1 -AltF4Only -WaitSeconds 150` profile also passed: PL011 Alt+Tab selects the secondary client, then sends the xterm Alt+F4 sequence; the secondary receives `xdg_toplevel.close`, and the primary confirms focus restoration and a one-window catalog. Both QEMU profiles verify close delivery and focus restoration; physical keyboard input is not covered.

The compositor consumes Alt+F10 as an OS-owned maximize/restore shortcut for the focused non-minimized toplevel, sends the matching xdg-shell configure state, and suppresses the matching key release from the client. On 2026-11-30, `scripts/run-wayland-qemu.ps1 -AltF10Only -WaitSeconds 60 -PostPassSeconds 2` passed on x86-64: QMP maximized the Welcome window to the 1280×800 display work area (1280×752), then restored it to 320×180. `scripts/run-aarch64-wayland-qemu.ps1 -AltF10Only -WaitSeconds 90` passed on AArch64: PL011 injected the Alt+F10 CSI sequence, the window reached 1024×720, then returned to 320×180. Both acceptance profiles check old shared-memory buffer reclamation and leave a post-pass kernel-fault window. Physical-keyboard input is not covered.

The Alt+Tab switcher keeps minimized toplevels in its focus cycle and restores a selected minimized window, so keyboard-only desktop sessions can reach windows without using the Dock. Its overlay shows the focused window's neighborhood when the list exceeds the screen's row budget and dims minimized entries. On 2026-11-30, `scripts/run-wayland-qemu.ps1 -AltTabOnly -WaitSeconds 120 -PostPassSeconds 2` passed on x86-64: QMP sent three Alt+Tab cycles across two isolated Welcome clients, both clients reported keyboard focus entry, and releasing Alt dismissed the switcher. The AArch64 runner gained an `-AltTabOnly` profile on 2026-11-30; `scripts/run-aarch64-wayland-qemu.ps1 -AltTabOnly -WaitSeconds 150` passed with three PL011 Alt+Tab chords across two isolated clients, focus-entry callbacks from both clients, and switcher dismissal on Alt release. The runner stages the compositor, Welcome clients, and mlibc interpreter/runtime modules required by these dynamic ELFs even when the base ESP manifest is stale. Physical-keyboard behavior is not covered by either QEMU run. On 2026-12-24, the x86-64 runner added a built-in Meta+Tab fallback (Meta+Shift+Tab for the reverse direction) that enters the same switcher overlay, cycles once per Tab press and dismisses when the last Meta key is released without Alt held. `-AltTabOnly` now sends three Alt+Tab cycles, releases Alt, then one Meta+Tab cycle and releases Meta; `scripts/test-desktop-window-controls-qemu.ps1 -AltTab` wraps that profile. Two full runs passed with four focus cycles, four focus-entry callbacks, both Alt- and Meta-release dismissal markers and the Meta+Tab cycle marker. This reuses the existing window-list switcher and is not a persistent thumbnail Task View; mouse/Enter selection, previews, pinning, the reverse Shift+Meta+Tab direction, user-configured Meta+Tab precedence and AArch64/physical-keyboard behavior remain unverified.

Alt+F3 now opens the OS-owned window actions menu for the focused toplevel; the existing Up/Down, Enter, and Escape handling selects maximize/restore, minimize, and close without a pointer. The shortcut consumes its matching key release and clears modifiers already delivered to the application before entering the menu. QEMU acceptance on x86-64 and AArch64 opens the menu twice, maximizes Welcome to the work area, restores it to 320×180, and confirms each retired SHM buffer is reclaimed. The x86-64 profile injects keys through QMP; AArch64 injects the equivalent ANSI key sequences through PL011. Both runs include a post-pass kernel-fault window. This does not cover physical keyboard devices or the other menu actions.

Alt+F7 enters a keyboard window-move mode for a normal, non-minimized toplevel. Arrow keys move it in bounded 16-pixel steps, Enter keeps the new position, Escape restores the starting position, and a mouse press exits the keyboard mode. The mode has a visible on-screen hint and keeps popup children aligned while moving; it refuses to start during pointer grabs, drag-and-drop, or maximized/fullscreen states. On 2026-11-30, both `scripts/run-wayland-qemu.ps1 -KeyboardMoveOnly` and `scripts/run-aarch64-wayland-qemu.ps1 -KeyboardMoveOnly` passed. Each injected Alt+F7, moved the focused window, verified Escape restored its original coordinates, then moved it down 16 pixels and verified Enter committed the new coordinates. x86-64 uses QMP; AArch64 uses PL011 CSI input. Physical keyboard devices remain untested.

Alt+F8 similarly enters keyboard resize mode. Arrow keys request bounded 16-pixel size changes through xdg-shell configure events, honoring the client's min/max size and the display bounds; Enter keeps the latest size request and Escape sends a configure for the starting size. A mouse press ends the mode. The standalone Welcome client now applies configured dimensions, repaints to the new size, and holds retired SHM mappings until `wl_buffer.release`; busy buffers coalesce repaint requests. AArch64 PL011 input now decodes xterm CSI arrow and modified function-key sequences, including `ESC [ 19 ; 3 ~` for Alt+F8. Both ISA builds pass. On 2026-11-30, `scripts/run-wayland-qemu.ps1 -WelcomeResizeOnly -WaitSeconds 180 -PostPassSeconds 3` and `scripts/run-aarch64-wayland-qemu.ps1 -WelcomeResizeOnly -WaitSeconds 90` passed: both resized Welcome from 320×180 to 336×180 and reclaimed the old SHM buffer; the x86-64 run also had a three-second post-pass window, and the AArch64 runner checked its own three-second fault window. After the AArch64 input parser change, `scripts/run-aarch64-wayland-qemu.ps1 -AppLaunchOnly -WaitSeconds 180` also passed the Dock keyboard launch/dismissal regression.

On 2026-11-30, AArch64 Wayland input gained an optional secondary PL011 backend. The kernel only maps and polls the second FDT-described `arm,pl011` when the boot module catalog contains the exact `input:aux-pl011-mouse` opt-in marker; the primary PL011 remains the keyboard and console. `scripts/run-aarch64-wayland-qemu.ps1 -RequirePointer -WaitSeconds 60` passed: the test injected Microsoft serial-mouse packets through a socket-backed second UART, observed the guest receive data, and verified Wayland pointer enter, motion, left press, and release. The same run logged the Wayland compositor/client protocol smoke, surface composition, viewporter, xdg v5/v6/v7 state checks, and Mesa EGL context initialization. The pointer smoke does not verify QEMU's `msmouse` event path or physical hardware; USB/virtio/HID support remains absent. This path uses no DMA and does not relax SMMU policy.

The core `wl_data_device_manager` now bounds live data sources to 64 globally and 8 per client, and data-device objects to 64 globally and 8 per client. Exceeding a quota is reported as a Wayland protocol error before allocating the object; destroying a source or device returns its slot. This closes a compositor-wide resource-exhaustion path where one client could occupy all clipboard/data-device slots. On 2026-12-02, x86-64 `scripts/run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 180` and AArch64 `scripts/run-aarch64-wayland-qemu.ps1 -RequirePointer -WaitSeconds 180` passed runtime checks for both per-client limits: each accepted eight objects, rejected the ninth, reclaimed the client's slots on disconnect, then allowed a new client to allocate and release eight objects. On 2026-12-03, both x86-64 `-WaylandOnly` and AArch64 `-RequirePointer` QEMU runs filled all 64 live sources, then used a ninth empty client to verify that the global overflow request receives a protocol error without allocating an object; the 64-device pool passed the same check. Disconnecting all stress clients returned both counts to baseline. The Linux per-process file-descriptor limit is now 64 so the compositor smoke can hold both endpoints of these in-process AF_UNIX connections.

The compositor also advertises `zwp_primary_selection_device_manager_v1`. Primary-selection sources reuse the bounded source pool and MIME transfer path; primary-selection devices have their own 64-global/8-per-client quota. Setting a selection requires a source owned by the requesting client plus an input serial recorded for the currently focused client. Selection offers are delivered only to the focused client, and reads through a retained offer are rejected after focus moves elsewhere. The build script generates and links the unstable protocol server code for x86-64 and AArch64. On 2026-12-01, `scripts/run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 180` and `scripts/run-aarch64-wayland-qemu.ps1 -RequirePointer -WaitSeconds 180` passed: both used real pointer input to transfer primary-selection bytes between clients through `SCM_RIGHTS`, verified serial authorization, cleared the selection and restored focus. The x86-64 full Wayland run also passed popup-grab dismissal after the pointer press/release sequence was made deterministic.

The compositor now advertises `xdg_activation_v1`. It issues 128-bit random, one-use tokens only when the requester supplies an input serial owned by that client and recorded within the previous 10 seconds; tokens themselves expire 10 seconds after issuance and can be bound to an app ID. The app ID is client-controlled metadata and only narrows the token's target. Activation is ignored for unknown, expired, reused, or mismatched tokens. A valid activation for a not-yet-mapped toplevel is held until its first mapped commit. On 2026-12-01, x86-64 full Wayland QEMU acceptance and AArch64 `-RequirePointer` acceptance verified the real libwayland client flow: an input-serial token is transferred across clients, mismatched app ID is rejected, the valid token is held until the target's first mapped commit and then transfers compositor keyboard focus, and a replayed token has no effect. The client protocol header is generated and linked for both ISA builds.

The compositor advertises `wp_cursor_shape_manager_v1` v1 for its single pointer seat. Creating a shape device requires a `wl_pointer` owned by that client; live devices are capped at 64 globally and 8 per client, and destroying the pointer also destroys its shape devices. Shape changes require the latest pointer-enter serial and are ignored when that client does not own pointer focus. The built-in static system theme now embeds 17 classic 32x32 cursor sprites from [`assets/cursors/Classic_Cursors`](../assets/cursors/Classic_Cursors), with hotspot coordinates from `hotspots.json`; `scripts/generate-classic-cursor-header.py` turns the SVG sources into the checked-in [`classic_cursor_assets.h`](../kernel/user/classic_cursor_assets.h), so normal builds do not require Pillow. It maps the default, help, progress, wait, text, hand, move, prohibited, and common resize shapes; shapes without a supplied sprite retain the primitive renderer. Progress/wait art remains static, with no cursor animation. An application cursor surface remains supported through `wl_pointer.set_cursor`, and Dock/window menus temporarily use the OS arrow. Tablet-tool requests fail closed because no tablet input global is available. On 2026-12-02, x86-64 `scripts/run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 120` and AArch64 `scripts/run-aarch64-wayland-qemu.ps1 -RequirePointer -WaitSeconds 180` passed the then-current full QEMU acceptance. A runtime libwayland client created and mapped a toplevel, obtained an enter serial through the compositor's pointer dispatcher, changed the shape from `pointer` to `text`, verified that a stale serial was ignored, then destroyed the device and surface without leaking surfaces. This protocol smoke injects pointer motion into the compositor dispatcher; the AArch64 profile separately exercises the PL011 serial mouse. On 2026-12-04, both x86-64 `scripts/run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 600` and AArch64 `scripts/run-aarch64-wayland-qemu.ps1 -RequirePointer -WaitSeconds 240` passed full QEMU acceptance. Both logged `Classic cursor theme bitmap/hotspot render PASS` plus the `wp_cursor_shape_v1` enter-serial/shape/stale-serial runtime acceptance.

The compositor now advertises `wp_fractional_scale_manager_v1` v1. Each client may create one scale object per surface, up to 64 objects globally and 8 per client; surface destruction also releases its scale object. The compositor sends `preferred_scale=120` (1.0x) when the object is created, matching the only currently exposed framebuffer output, whose `wl_output.scale` and preferred buffer scale are both 1. On 2026-12-02, x86-64 `scripts/run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 180` and AArch64 `scripts/run-aarch64-wayland-qemu.ps1 -RequirePointer -WaitSeconds 180` passed a libwayland client runtime handshake that creates a surface, receives `preferred_scale=120`, destroys the scale and surface, and verifies cleanup. Non-integer output scaling and scale changes on output migration remain unimplemented.

The compositor now advertises `zwp_text_input_manager_v3` v1 and follows keyboard focus with text-input enter/leave events. Focused clients can enable or disable an input object transactionally; under the selected US or Dvorak layout, printable ASCII key presses produce `commit_string`, Backspace produces `delete_surrounding_text`, and multiline/terminal Enter commits a newline. Shift/Caps Lock are honored, and Control/Alt/Super combinations are left for shortcuts. Surrounding-text payloads are not retained; only the byte range for the current selection or preceding UTF-8 codepoint is kept for Backspace. The compositor also implements a bounded Multi_key Compose flow: it shows preedit for the Compose key and first character, then commits a small built-in table of UTF-8 accents and common symbols. It is not a full IME: arbitrary keymaps, language-specific composition engines, candidate UI, and general non-ASCII input remain unsupported. On 2026-12-02, both ISA builds passed. AArch64 `scripts/run-aarch64-wayland-qemu.ps1 -RequireInput -WaitSeconds 180` passed the full QEMU acceptance, including a PL011-injected `a` producing `commit_string("a")` followed by `done`. x86-64 `scripts/run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 180` passed the full QEMU acceptance, including the QMP-injected `a`, xdg parent/child grouping, and minimized-window checks. Its first attempt timed out after xdg-decoration without a kernel panic; the retry with stage progress logs passed.

The compositor now advertises `zxdg_exporter_v2` and `zxdg_importer_v2`. A live toplevel can be exported by its owning client with a 128-bit random bearer handle; an importing client can attach its own toplevel as a transient child, so cross-process dialogs follow the existing stacking and parent cleanup behavior. Exported handles may be imported more than once. Exported and imported objects are bounded to 64 globally and 8 per client; revoking an export invalidates its imports, sends `destroyed`, and detaches their child relationships. Parent role destruction revokes its exports, and cyclic/overlong parent chains are ignored. On 2026-12-02, x86-64 `-WaylandOnly` and AArch64 `-RequireInput` full QEMU acceptance passed a runtime client smoke using two independent Wayland connections: it exports a mapped parent, imports and attaches a child from the other client, confirms the clients are distinct and the window group is combined, revokes the handle and checks `destroyed` plus detachment, then repeats through exported-parent surface destruction. The smoke transfers the handle in process; it validates compositor cross-client protocol behavior, not application-level D-Bus/IPC handle transfer between separate OS processes.

The compositor also implements `xdg_wm_dialog_v1` / `xdg_dialog_v1`. A toplevel may create one dialog object in its lifetime; destroying the toplevel makes the object inert, and destroying the dialog object removes its modal effect. A mapped dialog that calls `set_modal` keeps keyboard focus within its own subtree and suppresses pointer delivery to its direct parent's subtree outside the dialog subtree. Activation cancels pointer constraints, pointer grabs, drag-and-drop, and compositor move/resize interactions attached to the blocked area. Unrelated windows remain interactive, and clients must still implement their own parent-event filtering as required by the protocol. On 2026-12-02, x86-64 `-WaylandOnly` and AArch64 `-RequireInput` full QEMU acceptance passed with a protocol-client smoke that creates parent, dialog, and unrelated toplevels. It verifies automatic focus transfer, parent-focus trapping, the production pointer-dispatch path suppressing a synthetic click on the parent's exposed area, unrelated-window focus, `unset_modal`, dialog-object destruction, and surface cleanup. The pointer click in this protocol smoke is injected into the compositor input dispatcher; it does not claim physical-device validation.

The compositor now has four virtual workspaces. `Ctrl+Alt+Left/Right` switches workspace; adding Shift moves the focused toplevel and its transient group to the adjacent workspace. It remembers the last focused window per workspace, hides other workspace surfaces from rendering and hit testing, and cancels input grabs, constraints, popups and drag sessions attached to the workspace being left. Dock items still include windows from every workspace and activating one switches to its workspace; the Dock shows the active workspace number, and clicking that indicator advances to the next workspace. Desktop Session now exposes workspace-state query, workspace switching and moving a selected toplevel group to the next workspace through its trusted capability endpoint; window snapshots encode each window's zero-based workspace ID in state flags. Successful `Desktop Session` and OS Dock launch requests queue a bounded, short-lived activation by App Manager instance ID. When that instance maps a Wayland toplevel, the compositor raises it and transfers keyboard focus, including for catalogued applications without `DESKTOP_CONTROL`; this is OS-side policy based on verified process identity, not client-supplied `app_id` metadata. On 2026-12-02, AArch64 `-AppLaunchOnly` QEMU acceptance launched a second capability-zero Clipboard Example directly from the Dock and verified automatic activation of its mapped window while its privileged clipboard-control global remained withheld. Settings has a Desktop page to query/switch workspaces, select windows and move the selected window to its next workspace. On Settings, Tab cycles pages; on the Desktop page, Up/Down selects a window, Left/Right changes the active workspace, and Enter moves the selected window to its next workspace. These remain compositor-side Window Manager policy, with no kernel changes. Both ISA builds pass. On 2026-12-02, x86-64 `-AppLaunchOnly` QEMU acceptance exercised the Settings Desktop page through QMP, and AArch64 `-AppLaunchOnly` used PL011 input with automatic focus transfer; both moved window ID 2 from workspace 1 to 2 and confirmed the same ID in the refreshed snapshot. This checks QEMU and serial-input paths; physical keyboard/HID focus and input still need verification.

The compositor's fixed US XKB map now exposes Caps Lock as `Lock`, Num Lock as `Mod2`, Scroll Lock as `Mod3`, and the Windows keys as `Mod4`; lock changes are sent through `wl_keyboard.modifiers`. The keypad map switches between navigation and numeric symbols using Num Lock and Shift, and the compositor's text-input path commits keypad digits when that numeric level is active. x86-64 and AArch64 builds passed on 2026-12-02. x86-64 `-WaylandOnly` QEMU acceptance verifies Num Lock on/off masks, Scroll Lock on/off masks, KP7 number entry, Shift+KP7 navigation behavior, and no numeric text while Num Lock is off; AArch64 `-RequireInput` passes keyboard focus/keymap/press/release. On 2026-12-02, `scripts/check-wayland-keymap.ps1` built the parser from upstream [libxkbcommon 1.13.2](https://github.com/xkbcommon/libxkbcommon/releases/tag/xkbcommon-1.13.2) and compiled the exact shared map in `kernel/user/wayland_keymap.h`; it verified parsing and the `AC01`/`Shift+AC01` results (`a`/`A`). The checker and compositor share this header, so the test does not maintain a separate keymap copy. This validates the current built-in US map, not layout configuration, additional layouts, or physical keyboard LED control.

`zwp_pointer_constraints_v1` now applies constraint regions and locked-pointer cursor-position hints only on the associated `wl_surface.commit`, preserving Wayland's double-buffered state. Destroying an active locked-pointer object restores the compositor pointer to its committed hint when focus still belongs to that surface, updates pointer focus/hit testing, and sends absolute pointer events without fabricating relative-pointer motion. On 2026-12-03, the full x86-64 `-WaylandOnly` QEMU profile verified lock activation, hint commit, unlock warp, no fabricated relative motion, and accelerated/raw relative-pointer payloads with fractional carry. The AArch64 `-RequirePointer` profile injects a real auxiliary-PL011 mouse packet and verifies accelerated/raw relative-pointer values at 125%, then exercises drag-and-drop, activation, clipboard, and primary selection. The same AArch64 `-RequirePointer` run now verifies lock activation, relative-only motion while locked, restoration to the committed hint on unlock, and no fabricated relative motion during the warp. Physical pointer behavior remains hardware-unverified.

On 2026-12-02, Settings gained US/US-Dvorak switching through the trusted Desktop Session endpoint. The compositor sends updated XKB keymaps to existing `wl_keyboard` resources and keeps text-input mapping in sync; switching is rejected while keys remain held. The compositor stores keyboard layout, repeat preferences, and pointer speed in checksummed generation slots `/ext/system/.desktop-settings-v4a` and `v4b`. A write updates the inactive slot so, after a valid record exists, an interrupted save preserves the previous record. It imports single-file desktop-settings v3, keyboard-settings v2, and repeat-only v1 records. These settings survive compositor restarts during one boot, but `/ext` is a volatile RAM-backed filesystem and they do not survive OS reboot. Pointer speed is a bounded fixed-point scale on compositor pointer motion and relative-pointer events, with fractional movement retained between events. Relative-pointer messages send scaled deltas separately from the original unaccelerated deltas. Settings offers 50%, 75%, 100%, 125%, 150%, and 200% presets; the IPC accepts 25%–300%. On 2026-12-03, x86-64 `-PointerSpeedOnly` and AArch64 `-KeyboardLayoutOnly` QEMU runs changed the setting from 100% to 125% and observed the compositor update; the AArch64 run also verified the Dvorak keymap update. The x86-64 `-AppLaunchOnly` profile also passed app launch, workspace/layout controls, cross-client clipboard transfer, regular/primary clipboard clearing, and no-capability Dock activation. The settings client's clipboard receive path now closes each duplicated transfer FD after the roundtrip. x86-64 `-WaylandOnly` verifies accelerated/raw relative-pointer payload values and fractional carry using a test-set 125% factor; AArch64 `-RequirePointer` injects a real serial-mouse delta and verifies absolute pointer and accelerated relative delta `(5,-5)` versus raw `(4,-4)` at 125%, then passes drag-and-drop, activation, clipboard, and primary-selection acceptance. These checks do not verify corrupt-slot recovery, settings restoration after OS reboot, or physical USB/HID input. On 2026-12-03, the AArch64 `-AppLaunchOnly` Settings path also verified user-setting-driven absolute cursor displacement from a real auxiliary PL011 mouse packet: with speed set to 125%, raw `(4,4)` produced scaled `(5,5)` and moved the cursor from `(0,0)` to `(5,5)`. That focused pointer assertion passed. A 2026-12-03 follow-up traced the intermittent AArch64 cross-client clipboard receive failure to mlibc `nanosleep()` calling relative `clock_nanosleep(CLOCK_REALTIME, ...)`, which the kernel had rejected with `EINVAL`. Both ISA syscall paths now accept realtime IDs for relative sleep and compute absolute realtime deadlines against the kernel realtime clock. The dynamic mlibc smoke measures a 30 ms `nanosleep()` and requires at least 20 ms elapsed; it passed on x86-64 and AArch64. After the fix, `-AppLaunchOnly` passed twice on AArch64 and once on x86-64, with cross-client clipboard receipt and Settings/Dock assertions passing each time. On 2026-12-04, AArch64 `-AppLaunchOnly -WaitSeconds 180 -CpuCount 4` passed with four CPUs online; the unprivileged app transferred regular clipboard data to Settings, Settings workspace/layout/pointer-speed assertions passed, Dock relaunched the sample, and Force Quit destroyed both Wayland connections and reclaimed the app surface. Regular and primary selection validation now accepts a serial recorded for the submitting client within 10 seconds even if focus changes before request dispatch; unrelated input actions still require current focus. This validates the configured smoke path, not broad Wayland compatibility. The implemented Compose table covers selected accented Latin letters and common symbols; arbitrary layouts, language-specific IME, candidate UI, and general non-ASCII text input remain unsupported.

On 2026-12-03, the trusted Desktop Session v1 endpoint gained bounded keyboard-repeat rate/delay settings. Settings can cycle default (25 Hz/600 ms), fast, slow, and disabled profiles; the compositor broadcasts the selected values with `wl_keyboard.repeat_info` to every bound v4+ keyboard resource. Repeat rate is limited to 0–60 Hz and delay to 100–2000 ms. This configures Wayland client-side repeat behavior; the compositor does not synthesize extra key events. Pointer-speed UI changes and compositor update are covered by x86-64 and AArch64 QEMU settings tests. The x86-64 Wayland client verifies accelerated versus raw relative-pointer deltas and fractional carry at test-set 125%; the AArch64 `-RequirePointer` run injects a real serial-mouse delta and verifies absolute pointer and accelerated relative delta `(5,-5)` versus raw `(4,-4)` at 125%. User-setting-driven absolute cursor displacement, physical USB/HID pointer behavior, and physical-device keyboard repeat behavior remain unverified.

On 2026-12-03, the Wayland window-menu Force Quit path was tightened and runtime-verified. The App Manager now reports `TERMINATE_INSTANCE` success only if the scheduler kills a live thread in the tracked app group. Before requesting termination, the compositor walks the live Wayland display client list and resolves each connection's kernel-authenticated peer PID through the App Manager while its live-instance record still exists. It snapshots up to 64 matching connections (the Linux fd table limit); if the bound is exceeded it refuses the operation instead of leaving a partial cleanup. After the App Manager confirms termination, the compositor destroys each snapshotted client, including connections that have not created a window, so libwayland runs its normal resource destructors and immediately releases the app's windows. Both `scripts/run-wayland-qemu.ps1 -AppLaunchOnly -WaitSeconds 60` and `scripts/run-aarch64-wayland-qemu.ps1 -AppLaunchOnly -WaitSeconds 60` passed: each launched the Clipboard Example from the Dock, which held two independent Wayland connections (one with its window and one idle connection); Force Quit was accepted, both clients were disconnected, and the matching window surface was reclaimed. This verifies multi-connection cleanup in that sample on both ISAs; arbitrary client workloads and complete process resource cleanup are not established by this check.

On 2026-12-03, the server-decoration touch close action was changed to wait for release and repeat the hit test against the captured window. The x86-64 `-WaylandOnly` and AArch64 `-RequireInput` full QEMU profiles pass a compositor input-dispatch smoke that verifies: down does not close; moving outside the close target and releasing does not close; a new down/up on the target delivers exactly one `xdg_toplevel.close`. This validates compositor-side touch dispatch, not USB HID transport or a physical touchscreen.

On 2026-12-03, x86-64 `scripts/run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 420` and AArch64 `scripts/run-aarch64-wayland-qemu.ps1 -RequireInput -WaitSeconds 360` passed full QEMU acceptance with normalized synthetic contacts injected through the compositor input dispatcher. Shell-owned contacts are consumed without `wl_touch` delivery to the app: a tap opens the Dock launcher, an outside tap dismisses it, and repeated taps cycle through all workspaces before restoring the starting workspace. The server-decoration smoke verifies that a titlebar touch captures a move and changes the clamped window origin. A bottom-right border drag captures resize edges, receives the expected xdg configure, allocates and attaches a matching-size SHM buffer, ACKs and commits it, then verifies the committed geometry, center pixel, frame callback, and buffer release. The decoration destruction smoke confirms its close-button rendering across the pending-destroy commit boundary. The launcher-row selection smoke passed on x86-64 and AArch64; these protocol-only profiles lack App Manager authority, so they verify selection, dismissal, and activation-queue stability rather than launching a process. A new runtime smoke uses a real client `wl_touch.down` serial to open the xdg window menu, selects maximize and restore with compositor-owned touch rows, and verifies the xdg maximized configure state and original window position on both ISAs. Physical USB/HID touch remains unverified.

2026-12-03 USB follow-up: `usbh_control_transfer` now propagates per-port mutex acquisition failures and returns an error if releasing the mutex fails, instead of submitting a control URB after a failed lock operation. EHCI startup and PCD interrupt handling reconcile each live root-port connection bit with the tracked child state, including when CSC was already cleared; hub event handling applies the same state comparison and releases stale child state if a device disconnects during reset. Kernel `kvprintf` now serializes complete output records with an IRQ-safe spinlock, preventing concurrent ACPI, kernel, and user diagnostics from interleaving character by character. The full AArch64 build succeeded, including Mesa, the Wayland compositor/client, and the Ring 3 CherryUSB host; Limine verified 29 assembled boot paths. The failed attempt preserved in `build/usb-acceptance-console.log` (2026-12-03 14:49) received the initial address-zero GET_DESCRIPTOR response, then timed out on SET_ADDRESS; source review has not established a confirmed root cause. The retained `build/qemu-aarch64-wayland-usbhid.log` (15:57) later records the USB HID keyboard interface becoming ready, a Ring 3 keyboard event, and Wayland key press/release plus text-input commit/done passing; this confirms the QEMU virtual USB keyboard path. That log contains no USB HID mouse interface or USB mouse event. A later run was reported to pass the USB mouse gate, but its referenced `build/qemu-aarch64-wayland.log` is unavailable as USB evidence; the available PL011 mouse injection path is serial input, not USB. The reported USB mouse result therefore cannot be independently verified and USB mouse runtime remains unverified. Physical USB hardware and touchscreen input also remain unverified.

2026-12-03 Wayland Compose progress: the compositor handles the Linux Compose key (`KEY_COMPOSE`/XKB `Multi_key`) in an enabled text-input-v3 session. It sends preedit updates for Compose and the first printable character, commits selected UTF-8 accent/symbol pairs, and clears composition on Escape, Backspace, modifier interruption, focus loss, input disable, or input-state reset. The x86-64 and AArch64 compositor/client builds passed, and the libxkbcommon checker accepted both US/Dvorak keymaps with Multi_key. End-to-end acceptance now passes on both architectures: x86-64 `scripts/run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 420` and AArch64 `scripts/run-aarch64-wayland-qemu.ps1 -RequireUsbHid -WaitSeconds 180`. QMP injected Compose, apostrophe, and E; each text-input-v3 client observed the preedit stages, committed UTF-8 `é`, and received the cleared preedit. The retained AArch64 log verifies Ring 3 CherryUSB keyboard delivery; a later USB mouse pass was reported but its referenced log is unavailable, so mouse delivery remains unverified; the x86-64 run passed the complete Wayland profile, including keyboard lock/keypad input after updating its expected commit count for `a`, `é`, and `7`. These runs verify QEMU virtual input only. The Compose table remains limited; arbitrary layouts, language-specific IME, candidate UI, general non-ASCII input, and physical USB keyboard behavior remain unverified.

2026-12-03 input-method v2 compositor and service slice: the compositor advertises `zwp_input_method_manager_v2` only to catalog-authorized clients with `OS_APP_CAPABILITY_INPUT_METHOD`, accepts one active owner, and synchronizes activation, focus, surrounding text, content type, and text-change cause with text-input-v3. It applies input-method commit/preedit/delete requests to the focused text-input-v3 client and implements the exclusive keyboard-grab resource with keymap, repeat, key, and modifier events. OS compositor shortcuts continue to run before the grab; grabs are refused while keys are held, and late releases for keys owned by a grab are suppressed after its release. Input popup surfaces have a distinct role, are shown only while the input method is active, follow the committed text cursor rectangle, and are clipped to the output bounds; the role is checked against xdg, subsurface, cursor, and drag-icon role assignment. A separate hidden built-in system-service catalog entry grants the input-method capability to the Wayland text-entry service; x86-64 and AArch64 build scripts stage that service as a boot module. The service supports basic US/Dvorak ASCII typing, Enter/Tab, UTF-8-aware Backspace, and the same bounded Multi_key Compose table as the compositor fallback, including preedit and cancellation. Compose preedit now has a small XRGB8888 popup label at the text cursor; it indicates the Compose state and first character, not a language-specific candidate list. Keyboard chords outside compositor-reserved shortcuts are not forwarded by this minimal service. The service receives surrounding-text updates for deletion but only keeps cursor, selection, and previous-character byte counts in memory; it does not log or persist the surrounding text. The x86-64 and AArch64 Wayland component builds passed after popup integration. On 2026-12-04, x86-64 QEMU `scripts/run-wayland-qemu.ps1 -TextInputOnly -WaitSeconds 180` passed with the persistent Welcome client: Compose opened a cursor-anchored popup, the first-character preedit appeared, UTF-8 `é` committed, and the popup was hidden after commit. The isolated profile reports this runtime path independently from the broader AppLaunch/Settings workflow, which remains incomplete; AArch64 runtime acceptance of the input-method service popup remains pending. This is a compositor and minimal service implementation slice, not full Wayland or IME completion.

2026-12-24 AArch64 desktop rebuild recovery: the local AArch64 toolchain inputs were restored from Ubuntu arm64 cross packages `libgcc-14-dev-arm64-cross` 14.2.0-19ubuntu2cross1 and `linux-libc-dev-arm64-cross` 6.8.0-25.25cross1. With a local AArch64 clang wrapper, materialized mlibc `abi-bits` headers and locally patched freestanding C++ headers, current AArch64 mlibc shared libraries (`ld.so`, `libc.so`, `libpthread.so`, `libm.so`, `libdl.so`, `librt.so`), libffi 3.8.2, Wayland 1.26 static libraries, and current `os-wayland-framebuffer-demo.elf` (2,066,264 bytes), `os-wayland-welcome.elf` (602,128 bytes) and `os-wayland-input-method.elf` (231,360 bytes) were built; all three ELFs are ELF64 EM_AARCH64. With current mlibc installed in `build/aarch64-desktop-current-base` and the current AArch64 kernel, two clean `run-aarch64-wayland-qemu.ps1 -WelcomeResizeOnly` runs passed the persistent compositor, separate Welcome client, retired SHM buffer reclamation and M11 markers. A clean current-build `-RequireInput` run initially failed at `Wayland wl_touch protocol smoke failed: events=6 frames=6 cancels=1 overflow=0 errno=11` (`Wayland=False`); the failure was traced to the internal smoke using the screen center as an outside launcher point, while the AArch64 1024x768 launcher geometry is x=8 y=384 520x332, so the center (512,384) lies in the launcher header. The smoke now derives an outside point from `dock_launcher_geometry` above or below the launcher and rejects row/header points. Two clean AArch64 `-RequireInput` runs then passed Wayland compositor/client, Dock launcher/workspace, window-menu, UART keyboard and M11 markers. The separate `-AppLaunchOnly` flow still fails at cross-client clipboard (`ProviderInputInjected=True`, `ClipboardCrossClient=False`, `SettingsWorkspaceInjected=False`). Evidence: build/mlibc-aarch64-shared-setup3.log, build/mlibc-aarch64-shared-build4.log, build/mlibc-aarch64-shared-install.log, build/libffi-aarch64-build.log, build/wayland-aarch64-libraries-build.log, build/wayland-aarch64-demo-build-clean.log, build/aarch64-wayland-resize-clean.log and pass2.log, build/aarch64-wayland-resize-clean-serial.log and pass2.log, build/wayland-aarch64-demo-build-touchfix.log, build/aarch64-wayland-touchfix-pass1.log and pass2.log, build/aarch64-wayland-touchfix-serial-pass1.log and pass2.log, build/aarch64-wayland-applaunch-afterfix.log and serial. Limits: libgcc/UAPI packages, mlibc/Wayland build trees, patched freestanding headers and an MSYS AArch64 builtins overlay remain untracked local staging; no tracked setup script exists yet; AArch64 Mesa and static mlibc were not rebuilt in this round; the full AArch64 AppLaunch/Settings/clipboard workflow remains incomplete, and there is still no AArch64 Win32 personality.

2026-12-29 USB HID mouse runtime-acceptance preparation: the x86-64 `-CherryUsbOnly -CherryUsbHid` profile now boots the direct Wayland demo with the new `user:os-wayland-usb-hid-smoke` marker, which makes the kernel pass `--usb-hid-smoke` to the compositor. The profile adds the mlibc runtime modules and the demo ELF, and boots QEMU with `-machine q35,i8042=off`. QMP `input-send-event` selects a single input handler of the event's kind (the first handler bound to the requested console, otherwise the first unbound one); with the i8042 present the PS/2 mouse is registered before `usb-mouse` and consumes injected pointer events regardless of whether the guest enables the PS/2 driver. Removing i8042 leaves the USB mouse as the only mouse handler. The QEMU USB keyboard is bound to `video0` with `display=video0`; the VGA device is now listed before `usb-kbd` so that binding resolves at realize time, and QMP key events now name that console so they reach the USB keyboard rather than a PS/2 keyboard; the x86-64 injector sends relative X/Y, left/right/middle/side/extra presses and releases, and wheel-up plus wheel-down. Acceptance requires the Ring 3 service's `CherryUSB HID mouse interface ready` and `CherryUSB HID mouse input event delivered` markers plus the compositor's `Wayland x86_64 USB mouse enter/motion/click PASS` and `Wayland x86_64 USB mouse 5-button/vertical-wheel PASS` markers. The AArch64 `-RequireUsbHid` injector and smoke now require the same five buttons and both vertical wheel directions; this matters because a boot-protocol-only fallback cannot carry wheel or side buttons. QEMU's emulated USB mouse report descriptor advertises five buttons plus a vertical wheel (52-byte HID report), so side/extra are exercised; it has no AC Pan usage, so horizontal wheel remains covered only by the i8042 Explorer path and the bounded HID parser, not by `usb-mouse`. On AArch64 the normal session compositor now advertises the pointer capability when the kernel finds the CherryUSB host manifest or an auxiliary PL011 mouse backend (new `--desktop-pointer` argument); previously only the pointer-smoke and usb-hid-smoke profiles set `pointer_available`, so the normal AArch64 desktop had no Wayland pointer at all. A normal AArch64 session booted with the rebuilt kernel should log `Wayland compositor service: desktop pointer backend enabled` in addition to advertising `WL_SEAT_CAPABILITY_POINTER`. Both `scripts/build-cherryusb-ring3.ps1` architectures and both isolated `scripts/build-wayland-framebuffer-demo.ps1` compositor builds passed after these changes, and the isolated x86-64 kernel build produced an ELF containing the new marker and argument paths. After the syscall.c x86-only guard and the AArch64 smp owner-token link fixes, `scripts/build-aarch64-kernel-isolated.ps1` also produced `build/isolated-aarch64-kernel/kernel.elf`; that ELF contains `--desktop-pointer`, the CherryUSB host manifest tag, and the USB HID smoke markers. This entry is a test-path implementation record only: no QEMU run was performed in this round, so USB mouse runtime delivery on either ISA is still unverified. Reproduce from the isolated builds without touching the active ESP: `scripts/run-wayland-qemu.ps1 -CherryUsbOnly -CherryUsbHid -WaitSeconds 300 -StageLabel usbhidmouse -KernelImage build/isolated-x86_64-kernel/kernel.elf -CompositorImage build/usb-hid-mouse-wayland-x86_64/os-wayland-framebuffer-demo.elf` and `scripts/run-aarch64-wayland-qemu.ps1 -RequireUsbHid -WaitSeconds 240 -StageLabel usbhidmouse -KernelImage build/isolated-aarch64-kernel/kernel.elf -CompositorImage build/usb-hid-mouse-wayland-aarch64/os-wayland-framebuffer-demo.elf`. Each run must retain its serial log as evidence (`build/qemu-x86-cherryusb-only-usbhidmouse.log` and `build/qemu-aarch64-wayland-usbhidmouse.log`). Remaining: execute and retain those runs, physical USB hardware, horizontal-wheel transport, hotplug/disconnect recovery, and touchscreen input.

2026-12-29 mouse runtime acceptance: the x86-64 and AArch64 USB HID runs and the x86-64 VirtIO-input run now pass. The x86-64 USB HID run (`build/qemu-x86-cherryusb-only-usbhidmouse.log`) logs `CherryUSB HID mouse interface ready`, `CherryUSB HID mouse input event delivered`, `Wayland x86_64 USB mouse enter/motion/click PASS` and `Wayland x86_64 USB mouse 5-button/vertical-wheel PASS`. The AArch64 run (`build/qemu-aarch64-wayland-usbhidmouse.log`) logs the same interface/event markers, `Wayland AArch64 USB mouse enter/motion/click PASS` and `Wayland AArch64 USB mouse 5-button/vertical-wheel PASS`. The AArch64 first attempt failed because the base `esp_aarch64` still carried a 2026-12-07 CherryUSB driver that reported `CherryUSB OSAL child capability transfer failed`; staging the current `build/cherryusb-ring3-aarch64/driver-cherryusb-host.elf` plus a regenerated manifest and rerunning passed. A clean reproduction must update the AArch64 image or pass an equivalent updated `BaseEsp`. The AArch64 log still contains an independent `Wayland xdg-decoration smoke failed` line, which is not covered by this completion and must not be reported as resolved. The x86-64 VirtIO-input run (`build/qemu-x86-wayland-virtio-input-virtioinput.log`) logs `virtio-input: pointer ready = 64`, motion/button/wheel delivery and `Wayland pointer axis wheel/value120/frame PASS`; it also exposed two runner-only issues that were fixed: the `-VirtioInput` profile did not stage the mlibc runtime modules, and the final `$profilePassed` summary lacked a `VirtioInput` branch. The AArch64 session profile (`build/qemu-aarch64-wayland-desktop-pointer-session.log`) logs `Wayland compositor service: desktop pointer backend enabled` and passes Welcome resize. Limits remain: AArch64 VirtIO-input runner/runtime, physical hardware and hotplug, QEMU USB horizontal wheel (its `usb-mouse` has no AC Pan), VirtIO-input horizontal wheel/side-extra end-to-end coverage, Settings pointer-device selection, touchpad gestures and pointer acceleration. Details are in [the mouse QEMU record](evidence/input/20261229-mouse-qemu.md).

## Windows driver reimplementations

The Windows driver reimplementation snapshot is vendored under `third_party/windows-driver-reimpl/`: 409 per-driver C sources, the separate first-round `ntoskrnl.c` executive source, and 61 Win32 source files across 57 user-mode components (471 C files total). Its external status reports 409 drivers implemented and 38 remaining; coverage is based on the separate work-order CSV, not simple table subtraction. This is project-reported status, not verified completeness. Seventeen modified Win32 C files were refreshed on 2026-11-29; the workspace `ntoskrnl.c` copy now includes local selftest and bounds corrections while the external Downloads source is unchanged. A fresh compile of all 471 C sources passed with zero failures and zero warnings at synchronization, producing COFF objects only. The AMD64 COFF objects are not loadable driver packages. The round-one `ntoskrnl.c` object is translated to ELF and linked into x86-64; its missing NT I/O-manager imports fail closed. Broad diagnostic `DriverEntry` execution remains disabled: after local ALPC, ETW, and layout-check fixes, the temporary diagnostic still returns an unexpected nonzero status before the `IoCreateDevice` boundary; its cause remains under investigation. `scripts/build-windows-msvcrt-dll.ps1` was rerun against the synchronized source and its curated `msvcrt.dll` was repackaged as an x86-64 boot module; a focused x86-64 QEMU PE executable now loads the DLL recursively through an allowlisted `msvcrt.dll` -> `kernel32.dll` dependency chain and exercises malloc/free/string, sorting, and integer parsing APIs; this is not general Windows application compatibility. A native VFS `/dev/null` port implements basic EOF/discard/non-seekable behavior corresponding to part of Null.sys; x86-64 and AArch64 QEMU smoke verify open/write/read/lseek. The Win32 VFS shim also maps `\\.\NUL` to `/dev/null` behind a separate explicit per-thread device capability; the x86-64 PE runtime smoke verifies discard writes, EOF, character type, zero size via `GetFileSizeEx`, and close. This does not load the Windows source or reproduce its NT dispatch/security surface. See [Windows driver reimplementation integration](windows-driver-reimpl-integration.md) for the NT ABI gap and integration path. The OS has a PE user-mode loader and a separate capability-based ELF driver manager; the native driver manager does not load NT kernel `.sys` drivers directly, while the separate Windows DBT compatibility runner handles such images in Ring 3 under a bounded shim profile, and both host-side tests and x86-64 QEMU Ring 3 tests now load the local `Null.sys` through `DriverEntry` and exercise an authorized endpoint client's OPEN/WRITE/READ/QUERY_INFORMATION/CLOSE. The local `volume.sys` image now also reaches DriverEntry ACTIVE and completes a software-only PnP START in host tests and the x86-64 QEMU runner, though its non-PnP I/O is not supported. The x86-64 PE process loader accepts Windows GUI/CUI root executables and rejects Native-subsystem images before mapping them, so a native driver entry point cannot be mistaken for a user application.









2026-12-04 USB Printer Class bring-up: the isolated Ring 3 CherryUSB host now links an interface-class 7/subclass 1 driver for USB Printer Class protocols 1 and 2. It selects bounded bulk endpoints and exposes IEEE-1284 device ID, class port status, soft reset, and 4 KiB-staged bulk read/write. x86-64 and AArch64 host archives and driver images compile/link. No printer device has been run; there is no print spooler, application IPC, document renderer, IPP, or vendor protocol support. Details and limits are in [USB printing status](usb-printing.md).

2026-12-29 VirtIO-input pointer backend (opt-in): a new Ring 3 manifest service drives one modern VirtIO-input mouse (PCI `1AF4:1052`, class `0x090200`) through its event queue and injects validated relative motion, five buttons, and vertical/horizontal wheel through `SYS_INPUT_INJECT`. The kernel `CAP_INPUT` policy now accepts this exact PCI identity in addition to the existing EHCI class, on both x86-64 and AArch64; the same identity is checked when the Device capability is installed and again on every injection. The driver requires `VIRTIO_F_VERSION_1` and `VIRTIO_F_ACCESS_PLATFORM`, disables INTx, uses no MSI-X/IRQ/status queue, polls its 64-entry event queue, applies bounded report splitting to the 32-event kernel batch limit, and resets the device and injects `STATE_RESET` on faults. `scripts/build-virtio-input-driver.ps1` builds x86-64 and AArch64 ELF/manifest pairs; `scripts/build-x86_64.ps1 -VirtioInput` and `OS_AARCH64_VIRTIO_INPUT=1 scripts/build-aarch64.ps1` stage them and add boot modules; `scripts/run-wayland-qemu.ps1 -VirtioInput` attaches `virtio-mouse-pci` on root port 6 (`iommu_platform=on,vectors=0`) and checks the driver's ready/motion/button/wheel markers plus the compositor's vertical-wheel PASS marker. Host mapper/queue tests pass, and both driver targets and the modified x86-64/AArch64 kernel objects compiled. The x86-64 `-VirtioInput` QEMU profile has since passed (driver ready/motion/button/wheel plus the compositor's vertical-wheel PASS; see the mouse runtime acceptance entry above). The AArch64 runner now has `-VirtioInput`, `user:os-wayland-virtio-input-smoke` / `--virtio-input-smoke` support, QMP injection without a device selector, and an SMMUv3-backed `virtio-mouse-pci`; its modified main and compositor objects compile, but the AArch64 QEMU runtime and full image remain unverified. Horizontal wheel is mapped and host-tested only because QEMU's VirtIO-input mouse HID emulation never emits `REL_HWHEEL`; tablet/keyboard/status-queue support, interrupts, hot unplug, multiple devices, and physical hardware remain unimplemented. Details and acceptance steps are in [VirtIO-input pointer backend](virtio-input-pointer.md).

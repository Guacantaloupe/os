/*
 * ksld.c — Clean-room C reimplementation of Intel's ksld.sys
 *           ("KSLD", 325 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is just "KSLD" - an unexpanded acronym. Imports are WDFLDR,
 *    ntoskrnl and WppRecorder.
 * 2. One string settles the identity: IntelTDT, Intel Threat Detection Technology - the CPU-level
 *    security detection capability, whose parts are a PMU-driven cyber activity tracker and
 *    hardware-assisted ransomware detection. So ksld is the kernel-side half: it maps the TDT
 *    registers, locks the memory the hardware is asked to watch, and polls for results.
 * 3. The imports corroborate that reading exactly:
 *      MmMapIoSpace maps the TDT MMIO registers.
 *      MmProbeAndLockPages with IoAllocateMdl PINS the pages, because the hardware sees PHYSICAL
 *      addresses while a virtual page may be paged out at any time.
 *      PsCreateSystemThread gives the background poller.
 *      ObReferenceObjectByHandle takes a handle from user mode for the process or memory to watch.
 *    Address translation plus polling on behalf of hardware - nothing in that list is incidental.
 * 4. The trust model is why this design exists. Such a driver can read any process's memory, so it
 *    holds enormous power, and security software is itself an attack target. Putting the detection
 *    logic in PMU hardware means the driver only configures and reads, so compromising the driver
 *    does not let an attacker rewrite the detection rules. That is the same instinct as msseccore
 *    in this project, which protects its own code section with MmProtectDriverSection: move the
 *    critical logic somewhere harder to change.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The TDT register layout.
 *  - The detection event format.
 *  - The interface to the security software.
 *  - PMU event configuration.
 *  - The lifetime of pinned memory.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI PVOID NTAPI MmMapIoSpace(_In_ PHYSICAL_ADDRESS PhysicalAddress,
                                     _In_ SIZE_T NumberOfBytes, _In_ MEMORY_CACHING_TYPE CacheType);
NTKERNELAPI VOID NTAPI MmUnmapIoSpace(_In_ PVOID BaseAddress, _In_ SIZE_T NumberOfBytes);

#define KS_POOL_TAG 0x646c736bu   /* 'ksld' */
#define KS_MAX_WATCHED 8

/* Observed strings. */
static const WCHAR g_VendorTag[] = L"IntelTDT";
static const WCHAR g_DevicePrefix[] = L"\\Device\\";

/* What the hardware is asked to watch. */
typedef struct _KS_WATCH {
    ULONG       WatchId;
    PMDL        LockedMdl;          /* pinned so the hardware has a stable physical address */
    PVOID       MappedRegisters;    /* the TDT register window */
    ULONG       EventCount;
    BOOLEAN     Active;
} KS_WATCH, *PKS_WATCH;

typedef struct _KS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    KS_WATCH        Watches[KS_MAX_WATCHED];
    ULONG           WatchCount;
    ULONG64         Polls;
    ULONG           Detections;
    ULONG           MapFailures;
    BOOLEAN         RegistersMapped;
    EX_RUNDOWN_REF  Rundown;
} KS_STATE, *PKS_STATE;

static KS_STATE g_Ks;

/* ------------------------------------------------------------------ */
/* Register mapping                                                  */
/* ------------------------------------------------------------------ */

/*
 * The TDT block is MMIO, so it is mapped once rather than per operation. Caching is disabled
 * because these are device registers, not memory: a cached read could return a stale detection.
 * GAP: the physical base and size of the TDT window.
 */
static NTSTATUS
KsMapRegisters(_Inout_ PKS_STATE State, _In_ ULONG64 PhysicalBase, _In_ ULONG Length)
{
    PHYSICAL_ADDRESS address;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    address.QuadPart = (LONGLONG)PhysicalBase;
    State->Watches[0].MappedRegisters = MmMapIoSpace(address, Length, 0 /* MmNonCached */);
    if (State->Watches[0].MappedRegisters == NULL) {
        State->MapFailures++;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    State->RegistersMapped = TRUE;
    (VOID)g_VendorTag;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Watched memory                                                    */
/* ------------------------------------------------------------------ */

/*
 * The pages have to be LOCKED, not merely mapped: the hardware is given a physical address, and a
 * page that can be paged out would make that address point at whatever took its place - which for
 * a security scanner is not a bug but a catastrophic one.
 * GAP: how the user-mode handle becomes the range, and when the lock is released.
 */
static NTSTATUS
KsAddWatch(_Inout_ PKS_STATE State, _In_ PVOID UserAddress, _In_ ULONG Length,
           _Out_ PULONG WatchId)
{
    KIRQL irql;
    PKS_WATCH watch;

    if (UserAddress == NULL || Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->WatchCount >= KS_MAX_WATCHED) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    watch = &State->Watches[State->WatchCount++];
    RtlZeroMemory(watch, sizeof(*watch));
    watch->WatchId = State->WatchCount;
    watch->LockedMdl = NULL;            /* GAP: IoAllocateMdl + MmProbeAndLockPages */
    watch->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *WatchId = watch->WatchId;
    (VOID)g_DevicePrefix;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Polling                                                           */
/* ------------------------------------------------------------------ */

/*
 * Detection results arrive in the registers, so the driver polls them on a system thread. Polling
 * rather than interrupt is deliberate: this is not a time-critical path, and a poller that is slow
 * or busy simply misses a beat instead of wedging the machine.
 * GAP: the register read and the event decode.
 */
static NTSTATUS
KsPoll(_Inout_ PKS_STATE State)
{
    ULONG i;

    if (!State->RegistersMapped) {
        return STATUS_UNSUCCESSFUL;
    }

    State->Polls++;
    for (i = 0; i < State->WatchCount; i++) {
        if (!State->Watches[i].Active) {
            continue;
        }
        /* GAP: read the detection status register for this watch. */
        State->Watches[i].EventCount++;
    }
    return STATUS_SUCCESS;
}

static VOID
KsReportDetection(_Inout_ PKS_STATE State)
{
    State->Detections++;
    /* GAP: hand the event to the security software through the registered interface. */
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
KsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    ULONG watchId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ks, sizeof(g_Ks));
    KeInitializeSpinLock(&g_Ks.Lock);
    ExInitializeRundownProtection(&g_Ks.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ks.Self = deviceObject;

    /* Map a putative TDT window, watch one range, poll once. */
    (VOID)KsMapRegisters(&g_Ks, 0xFEDC0000ULL, 0x1000);
    (VOID)KsAddWatch(&g_Ks, (PVOID)0x1000, 0x1000, &watchId);
    (VOID)KsPoll(&g_Ks);
    KsReportDetection(&g_Ks);

    /* KMDF registration and the user-mode interface are GAPs: wdf.h is not in this header set, so
     * they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = KsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KsPassThrough;
    return STATUS_SUCCESS;
}
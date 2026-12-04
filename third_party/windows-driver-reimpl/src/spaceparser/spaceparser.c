/*
 * spaceparser.c — Clean-room C reimplementation of Microsoft's spaceparser.sys
 *                  ("Storage Spaces Parser driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Storage Spaces Parser driver"; two DLLs - ntoskrnl and storvsp.
 *    Strings: \Device\SpaceParser, \Device\Spaceport, the global symbolic name form
 *    \DosDevices\Global\Space#{%08lx-...}, and a handful of failure counters.
 * 2. Storage Spaces is Windows' software RAID: physical disks are pooled and virtual disks are
 *    carved out of the pool with mirroring or parity. The pool metadata is written to a fixed
 *    location on EVERY disk in the pool, redundantly and with a checksum, so at boot the driver
 *    has to read a copy, validate it, decide which copy is the newest - the disks can disagree
 *    when one was offline while the pool changed - and rebuild the pool/disk/virtual-disk map.
 *    That makes this a distributed state recovery problem, one level BELOW the volume rather
 *    than like a file system journal above it.
 * 3. \Device\Spaceport shows the pairing with spaceport.sys (already done here), the port driver
 *    for Storage Spaces. The storvsp import is the more interesting one: the Storage Virtual
 *    Service Provider is Hyper-V's storage virtualisation component, so parsed pools can back a
 *    guest's virtual disks. This is where the storage stack meets virtualisation.
 * 4. Two counter names reveal the internal structure: NumBucketLimitReached and
 *    MinEntriesFlushed. There is a BUCKETED index with a limit, and entries get flushed out of
 *    it - i.e. a bounded in-memory map that sheds entries rather than growing without limit in
 *    kernel memory.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The metadata layout and its checksum.
 *  - The arbitration rule among redundant copies.
 *  - Bucket size and the flush policy.
 *  - The interface to spaceport.
 *  - Coordination with storvsp.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define SP_POOL_TAG 0x70737073u   /* 'spsp' */
#define SP_MAX_DISKS 8
#define SP_MAX_VOLUMES 8
#define SP_BUCKET_LIMIT 6

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\SpaceParser";
static const WCHAR g_DosName[] = L"\\DosDevices\\SpaceParser";
static const WCHAR g_SpaceportName[] = L"\\Device\\Spaceport";
static const WCHAR g_GlobalSpaceFormat[] =
    L"\\DosDevices\\Global\\Space#{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}";
static const WCHAR g_ValueSummaryCount[] = L"SummaryCount";
static const WCHAR g_ValueLargeEventFailures[] = L"NumLargeEventFailures";
static const WCHAR g_ValueAllocationFailures[] = L"NumAllocationFailures";
static const WCHAR g_ValueBucketLimit[] = L"NumBucketLimitReached";
static const WCHAR g_ValueMinEntriesFlushed[] = L"MinEntriesFlushed";

/* A metadata copy on one disk. Each is a candidate for "the truth". */
typedef struct _SP_METADATA_COPY {
    ULONG       DiskIndex;
    ULONG64     Sequence;           /* higher wins when copies disagree */
    ULONG       Checksum;
    BOOLEAN     Valid;
} SP_METADATA_COPY, *PSP_METADATA_COPY;

/* One virtual volume carved from the pool. */
typedef struct _SP_VOLUME {
    GUID        VolumeGuid;
    ULONG64     SizeInBytes;
    ULONG       Redundancy;         /* 1 = simple, 2 = mirror, 3 = parity */
    BOOLEAN     Attached;
} SP_VOLUME, *PSP_VOLUME;

/* A bucketed index entry: bounded, and flushed out when the bucket is full. */
typedef struct _SP_BUCKET_ENTRY {
    ULONG       Key;
    ULONG       Value;
    BOOLEAN     InUse;
    BOOLEAN     Flushed;
} SP_BUCKET_ENTRY, *PSP_BUCKET_ENTRY;

typedef struct _SP_STATE {
    PDEVICE_OBJECT      Self;
    KSPIN_LOCK          Lock;
    SP_METADATA_COPY    Copies[SP_MAX_DISKS];
    ULONG               CopyCount;
    SP_VOLUME           Volumes[SP_MAX_VOLUMES];
    ULONG               VolumeCount;
    SP_BUCKET_ENTRY     Buckets[SP_BUCKET_LIMIT];
    ULONG               BucketLimitReached;
    ULONG               EntriesFlushed;
    ULONG               AllocationFailures;
    ULONG               LargeEventFailures;
    ULONG64             ChosenSequence;
    BOOLEAN             PoolRecovered;
    EX_RUNDOWN_REF      Rundown;
} SP_STATE, *PSP_STATE;

static SP_STATE g_Sp;

/* ------------------------------------------------------------------ */
/* Metadata recovery                                                 */
/* ------------------------------------------------------------------ */

/*
 * Copies can disagree when a disk was offline while the pool changed, so the highest valid
 * sequence wins. A copy that fails its checksum is discarded outright: believing it would
 * rebuild the pool from corrupt data.
 * GAP: the checksum algorithm and the on-disk layout.
 */
static NTSTATUS
SpAddCopy(_Inout_ PSP_STATE State, _In_ ULONG DiskIndex, _In_ ULONG64 Sequence,
          _In_ ULONG Checksum, _In_ BOOLEAN ChecksumValid)
{
    KIRQL irql;
    PSP_METADATA_COPY copy;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->CopyCount >= SP_MAX_DISKS) {
        State->AllocationFailures++;
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    copy = &State->Copies[State->CopyCount++];
    RtlZeroMemory(copy, sizeof(*copy));
    copy->DiskIndex = DiskIndex;
    copy->Sequence = Sequence;
    copy->Checksum = Checksum;
    copy->Valid = ChecksumValid;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

static NTSTATUS
SpChooseNewestCopy(_Inout_ PSP_STATE State)
{
    ULONG i;
    ULONG64 best = 0;
    BOOLEAN found = FALSE;

    for (i = 0; i < State->CopyCount; i++) {
        if (!State->Copies[i].Valid) {
            continue;                   /* a bad checksum is not a candidate */
        }
        if (!found || State->Copies[i].Sequence > best) {
            best = State->Copies[i].Sequence;
            found = TRUE;
        }
    }

    if (!found) {
        return STATUS_NOT_FOUND;        /* no usable copy: the pool cannot be recovered */
    }

    State->ChosenSequence = best;
    State->PoolRecovered = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Bucketed index                                                    */
/* ------------------------------------------------------------------ */

/*
 * The index is bounded. When the bucket limit is reached an entry is flushed rather than
 * growing the table, because this runs in kernel memory where unbounded growth is not an
 * option.
 * GAP: what the key and value actually map.
 */
static NTSTATUS
SpIndexPut(_Inout_ PSP_STATE State, _In_ ULONG Key, _In_ ULONG Value)
{
    ULONG i;

    for (i = 0; i < SP_BUCKET_LIMIT; i++) {
        if (State->Buckets[i].InUse && State->Buckets[i].Key == Key) {
            State->Buckets[i].Value = Value;
            return STATUS_SUCCESS;
        }
    }

    for (i = 0; i < SP_BUCKET_LIMIT; i++) {
        if (!State->Buckets[i].InUse) {
            State->Buckets[i].Key = Key;
            State->Buckets[i].Value = Value;
            State->Buckets[i].InUse = TRUE;
            State->Buckets[i].Flushed = FALSE;
            return STATUS_SUCCESS;
        }
    }

    /* Full: flush the oldest slot. */
    State->Buckets[0].InUse = FALSE;
    State->Buckets[0].Flushed = TRUE;
    State->BucketLimitReached++;
    State->EntriesFlushed++;
    State->Buckets[0].Key = Key;
    State->Buckets[0].Value = Value;
    State->Buckets[0].InUse = TRUE;

    (VOID)g_ValueBucketLimit;
    (VOID)g_ValueMinEntriesFlushed;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Volumes                                                           */
/* ------------------------------------------------------------------ */

/*
 * Each volume gets a GLOBAL symbolic name keyed by its GUID, so it is visible in every
 * session - the same mechanism ramdisk used with \global??.
 * GAP: the spaceport call that publishes the volume.
 */
static NTSTATUS
SpAddVolume(_Inout_ PSP_STATE State, _In_ const GUID *VolumeGuid, _In_ ULONG64 SizeInBytes,
            _In_ ULONG Redundancy)
{
    KIRQL irql;
    PSP_VOLUME volume;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->VolumeCount >= SP_MAX_VOLUMES) {
        State->AllocationFailures++;
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    volume = &State->Volumes[State->VolumeCount++];
    RtlZeroMemory(volume, sizeof(*volume));
    volume->VolumeGuid = *VolumeGuid;
    volume->SizeInBytes = SizeInBytes;
    volume->Redundancy = Redundancy;
    volume->Attached = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_GlobalSpaceFormat;
    (VOID)g_SpaceportName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING name;
    UNICODE_STRING dos;
    GUID volumeGuid;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sp, sizeof(g_Sp));
    KeInitializeSpinLock(&g_Sp.Lock);
    ExInitializeRundownProtection(&g_Sp.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sp.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    /* Three disks: the newest copy wins, one is rejected for a bad checksum. */
    (VOID)SpAddCopy(&g_Sp, 0, 100, 0xAABBCCDD, TRUE);
    (VOID)SpAddCopy(&g_Sp, 1, 105, 0x11223344, TRUE);
    (VOID)SpAddCopy(&g_Sp, 2, 999, 0xDEADBEEF, FALSE);      /* stale AND corrupt */
    (VOID)SpChooseNewestCopy(&g_Sp);

    (VOID)SpIndexPut(&g_Sp, 1, 10);
    (VOID)SpIndexPut(&g_Sp, 2, 20);

    RtlZeroMemory(&volumeGuid, sizeof(volumeGuid));
    (VOID)SpAddVolume(&g_Sp, &volumeGuid, 1024ULL * 1024 * 1024 * 1024, 2);

    (VOID)g_ValueSummaryCount;
    (VOID)g_ValueLargeEventFailures;
    (VOID)g_ValueAllocationFailures;
    /* Coordination with spaceport and storvsp is a GAP: their headers are not in this set, so
     * it is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SpPassThrough;
    return STATUS_SUCCESS;
}
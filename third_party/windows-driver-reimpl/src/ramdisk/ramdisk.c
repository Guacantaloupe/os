/*
 * ramdisk.c — Clean-room C reimplementation of Microsoft's ramdisk.sys
 *              ("RAM Disk Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "RAM Disk Driver"; ONE imported DLL only (ntoskrnl).
 * 2. It presents a range of non-paged memory as a disk: a DISK-class device that a
 *    file system can mount. Data lives in memory and is gone on reboot. The classic
 *    uses are boot images - WinPE's X: drive is a RAM disk - scratch space and
 *    benchmarks.
 * 3. Two things in the string table are worth reading:
 *      MinimumViewCount / DefaultViewCount expose the memory STRATEGY. The disk does
 *          not map all of its buffer into kernel address space; it uses MDLs and
 *          mapped views, mapping a region on demand and unmapping it afterwards. The
 *          view counts trade mapping overhead against kernel virtual address space -
 *          which mattered a great deal when that space was scarce.
 *      MarkRamdisksAsRemovable decides whether the device advertises itself as
 *          removable. A RAM disk really is removable in the physical sense (power off
 *          and it is gone), and the flag affects drive-letter assignment and whether
 *          "safely remove hardware" offers it.
 *    \global??\Ramdisk rather than a per-session \DosDevices\ link is also
 *    deliberate: the global prefix makes the name visible to every session, so all
 *    users see the same device.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - How the memory is allocated (contiguous? paged?).
 *  - The view-cache algorithm.
 *  - The full DISK IOCTL set.
 *  - When the volume is registered.
 *  - Interaction with volsnap and volmgr.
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

#define RD_POOL_TAG 0x6d617272u   /* 'rram' */
#define RD_DEFAULT_SIZE (64u * 1024u * 1024u)   /* 64 MiB */
#define RD_SECTOR_SIZE 512
#define RD_MAX_VIEWS 8

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\Ramdisk";
static const WCHAR g_GlobalLink[] = L"\\global??\\Ramdisk";
static const WCHAR g_ParametersKey[] = L"Parameters";
static const WCHAR g_ValueDiskSize[] = L"DiskSize";
static const WCHAR g_ValueMinimumViews[] = L"MinimumViewCount";
static const WCHAR g_ValueDefaultViews[] = L"DefaultViewCount";
static const WCHAR g_ValueMarkRemovable[] = L"MarkRamdisksAsRemovable";
static const WCHAR g_VolumeName[] = L"RamVolume";

/*
 * A mapped view: a window into the backing memory. Keeping a few alive avoids
 * mapping and unmapping on every I/O, but each one costs kernel virtual address
 * space.
 */
typedef struct _RD_VIEW {
    ULONG64 Offset;             /* into the backing buffer */
    ULONG   Length;
    PVOID   Mapped;             /* MmMapLockedPagesSpecifyCache result */
    BOOLEAN InUse;
} RD_VIEW, *PRD_VIEW;

typedef struct _RD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PVOID           Backing;
    ULONG64         DiskSize;
    ULONG64         SectorCount;
    RD_VIEW         Views[RD_MAX_VIEWS];
    ULONG           MinimumViewCount;
    ULONG           DefaultViewCount;
    ULONG           ViewMisses;
    ULONG           SectorsRead;
    ULONG           SectorsWritten;
    BOOLEAN         MarkRemovable;
    EX_RUNDOWN_REF  Rundown;
} RD_STATE, *PRD_STATE;

static RD_STATE g_Rd;

/* ------------------------------------------------------------------ */
/* Backing memory                                                    */
/* ------------------------------------------------------------------ */

/*
 * The backing store has to be non-paged: it is addressable from DPC level and must
 * never be swapped out, which would make the "disk" depend on a disk.
 * GAP: whether the original allocates one contiguous block or a list of chunks.
 */
static NTSTATUS
RdAllocate(_Inout_ PRD_STATE State, _In_ ULONG64 Size)
{
    if (Size == 0 || Size % RD_SECTOR_SIZE != 0) {
        return STATUS_INVALID_PARAMETER;
    }

    State->Backing = ExAllocatePool2(0x00000040u /* non-paged */, (SIZE_T)Size, RD_POOL_TAG);
    if (State->Backing == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    State->DiskSize = Size;
    State->SectorCount = Size / RD_SECTOR_SIZE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Views                                                             */
/* ------------------------------------------------------------------ */

/*
 * A read or write finds a cached view covering the range; on a miss the least
 * recently used one is dropped, but never below MinimumViewCount. That floor is what
 * gives the setting its name.
 * GAP: the replacement policy and how the MDL is built.
 */
static PRD_VIEW
RdAcquireView(_Inout_ PRD_STATE State, _In_ ULONG64 Offset, _In_ ULONG Length)
{
    ULONG i;
    ULONG inUse = 0;

    for (i = 0; i < RD_MAX_VIEWS; i++) {
        RD_VIEW *view = &State->Views[i];

        if (!view->InUse) {
            continue;
        }
        inUse++;
        if (Offset >= view->Offset && Offset + Length <= view->Offset + view->Length) {
            return view;                /* cached hit */
        }
    }

    State->ViewMisses++;

    /* A new view is only created when the floor allows dropping an old one. */
    if (inUse >= RD_MAX_VIEWS && inUse > State->MinimumViewCount) {
        for (i = 0; i < RD_MAX_VIEWS; i++) {
            if (State->Views[i].InUse) {
                State->Views[i].InUse = FALSE;
                State->Views[i].Mapped = NULL;
                break;
            }
        }
    }

    for (i = 0; i < RD_MAX_VIEWS; i++) {
        RD_VIEW *view = &State->Views[i];

        if (!view->InUse) {
            view->Offset = Offset;
            view->Length = Length;
            view->InUse = TRUE;
            /* GAP: IoAllocateMdl + MmMapLockedPagesSpecifyCache on the backing
             * range. */
            return view;
        }
    }

    return NULL;                        /* every view pinned: the floor was hit */
}

/* ------------------------------------------------------------------ */
/* Sector I/O                                                        */
/* ------------------------------------------------------------------ */

static NTSTATUS
RdTransfer(_Inout_ PRD_STATE State, _In_ ULONG64 SectorOffset, _In_ ULONG SectorCount,
           _Inout_updates_bytes_(SectorCount * RD_SECTOR_SIZE) PVOID Buffer,
           _In_ BOOLEAN Write)
{
    ULONG64 byteOffset;
    ULONG   byteLength;
    PRD_VIEW view;

    if (State->Backing == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    byteOffset = SectorOffset * RD_SECTOR_SIZE;
    byteLength = SectorCount * RD_SECTOR_SIZE;
    if (byteOffset + byteLength > State->DiskSize) {
        return STATUS_INVALID_PARAMETER;    /* past the end of the ramdisk */
    }

    view = RdAcquireView(State, byteOffset, byteLength);
    if (view == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (Write) {
        RtlCopyMemory((PUCHAR)State->Backing + byteOffset, Buffer, byteLength);
        State->SectorsWritten += SectorCount;
    } else {
        RtlCopyMemory(Buffer, (PUCHAR)State->Backing + byteOffset, byteLength);
        State->SectorsRead += SectorCount;
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
RdDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the DISK-class IOCTL set (geometry, length, properties, verify). */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
RdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING link;
    UCHAR sector[RD_SECTOR_SIZE];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rd, sizeof(g_Rd));
    KeInitializeSpinLock(&g_Rd.Lock);
    ExInitializeRundownProtection(&g_Rd.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&link, (PWSTR)g_GlobalLink);

    /* View policy from the registry; these two values are the whole tuning surface. */
    g_Rd.MinimumViewCount = 1;
    g_Rd.DefaultViewCount = 4;
    g_Rd.MarkRemovable = FALSE;

    status = IoCreateDevice(DriverObject, sizeof(RD_STATE), &name, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rd.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Rd;

    /* The global prefix, not \DosDevices: every session sees the same ramdisk. */
    (VOID)IoCreateSymbolicLink(&link, &name);

    if (NT_SUCCESS(RdAllocate(&g_Rd, RD_DEFAULT_SIZE))) {
        RtlZeroMemory(sector, sizeof(sector));
        (VOID)RdTransfer(&g_Rd, 0, 1, sector, FALSE);
        (VOID)RdTransfer(&g_Rd, 0, 1, sector, TRUE);
    }

    (VOID)g_ParametersKey;
    (VOID)g_ValueDiskSize;
    (VOID)g_ValueMinimumViews;
    (VOID)g_ValueDefaultViews;
    (VOID)g_ValueMarkRemovable;
    (VOID)g_VolumeName;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = RdDeviceControl;
    return STATUS_SUCCESS;
}
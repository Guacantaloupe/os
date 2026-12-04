/*
 * vid.c — Clean-room C reimplementation of Microsoft's Vid.sys
 *          ("Microsoft Hyper-V Virtualization Infrastructure Driver", 903 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Hyper-V Virtualization Infrastructure Driver"; six DLLs including winhvr, ksecdd and the KSR API set, and 250 strings - among the most of any
 *    driver here.
 * 2. Vid is the partition manager, not the hypervisor itself. Three layers: the hypervisor from the CPU's VT-x or AMD-V, this which creates and destroys partitions and manages
 *    their memory, and winhvr and vmbus for the guest interface.
 * 3. Its central job is GPA to SPA translation - guest physical to system physical - the same terminology scmbus's NFIT parsing uses. Every guest's "physical" memory is mapped by
 *    this driver onto real memory, which is the Second Level Address Translation the CPU implements in hardware and Vid builds and invalidates.
 * 4. ForceSmallPages is the size trade: two-megabyte pages are fast but waste memory and are awkward to reclaim, while frequent create-and-destroy workloads need 4 KB
 *    granularity. And ForceZeroOnFree is the isolation requirement - a freed page may be handed to a DIFFERENT guest, so not zeroing it leaks the previous tenant's data. Its
 *    being a switch suggests it may default off for performance, which is worth noting: in a single-tenant deployment isolation can be traded for speed.
 * 5. FreezeTimeInModernStandby is the subtle one. A guest has its own virtual clock, and during S0ix the host's time keeps running because the machine is only pretending to
 *    sleep - so a guest that followed along would fire timers that should not fire. So Vid freezes the guest's clock. It and intelpep's S0ix handling are two sides of one
 *    mechanism: one puts the machine into Modern Standby, the other decides what the guests experience while it is there.
 * 6. \Device\VidExo is a second device interface, separate because partition management and memory management carry different authority - a guest may manage its own memory
 *    without being able to touch another partition.
 * 7. Five layers of memory management exist under a guest, and two of them are tables this driver owns. Every access costs two page-table walks unless the TLB absorbs them,
 *    which is the real price of virtualisation memory - and 903 KB is what implementing SLAT, its invalidations and the reverse mapping for DMA remapping costs.
 * 8. Hyper-V now has eight components represented here, and this is the lowest of them: everything else runs inside partitions this one creates.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SLAT implementation.
 *  - Partition lifecycle.
 *  - The balloon protocol.
 *  - The winhvr interface.
 *  - How time freezing works.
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

#define VD_POOL_TAG 0x00646976u   /* 'vid' */
#define VD_MAX_PARTITIONS 4
#define VD_MAX_MAPPINGS 8
#define VD_LARGE_PAGE 0x200000ULL
#define VD_SMALL_PAGE 0x1000ULL

/* Observed strings: memory policy switches and the second device interface. */
static const WCHAR g_ValueForceSmallPages[] = L"ForceSmallPages";
static const WCHAR g_ValueForceZeroOnFree[] = L"ForceZeroOnFree";
static const WCHAR g_ValuePoolForMbp[] = L"UsePoolForMbpArray";
static const WCHAR g_ValueSkipSmallAlloc[] = L"SkipSmallLocalAllocations";
static const WCHAR g_ValueFreezeTime[] = L"FreezeTimeInModernStandby";
static const WCHAR g_ExoDevice[] = L"\\Device\\VidExo";
static const WCHAR g_GuidTemplate[] = L"{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}";

/* Which page size a partition's memory is backed by. */
typedef enum _VD_PAGE_SIZE {
    VdPageSmall = 0,                /* 4 KB: fine grained, more page-table work */
    VdPageLarge                     /* 2 MB: fast, wastes memory, hard to reclaim */
} VD_PAGE_SIZE;

/* A guest physical to system physical mapping - the whole point of this driver. */
typedef struct _VD_MAPPING {
    ULONG       MappingId;
    ULONG       PartitionId;
    ULONG64     GpaBase;
    ULONG64     SpaBase;
    ULONG64     Length;
    ULONG       LargePages;
    ULONG       SmallPages;
    BOOLEAN     Valid;
} VD_MAPPING, *PVD_MAPPING;

typedef struct _VD_PARTITION {
    ULONG           PartitionId;
    ULONG64         Guid[2];
    VD_PAGE_SIZE    PageSize;
    ULONG64         MemoryBytes;
    ULONG           Mappings;
    ULONG64         GuestTimeFrozen;    /* ticks the guest did not observe */
    ULONG           ZeroedPages;
    BOOLEAN         Running;
    BOOLEAN         TimeFrozen;
} VD_PARTITION, *PVD_PARTITION;

typedef struct _VD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VD_PARTITION    Partitions[VD_MAX_PARTITIONS];
    ULONG           PartitionCount;
    VD_MAPPING      Mappings[VD_MAX_MAPPINGS];
    ULONG           MappingCount;
    ULONG64         SpaUsed;
    ULONG           Invalidations;
    ULONG           DmaRemaps;
    ULONG           TimeFreezes;
    BOOLEAN         ForceSmallPages;
    BOOLEAN         ZeroOnFree;
    EX_RUNDOWN_REF  Rundown;
} VD_STATE, *PVD_STATE;

static VD_STATE g_Vd;

/* ------------------------------------------------------------------ */
/* Partitions                                                        */
/* ------------------------------------------------------------------ */

/*
 * Creating a partition is asking the hypervisor for an address space; everything the guest will see exists only after this succeeds.
 * GAP: the hypervisor call interface and the SLAT construction.
 */
static NTSTATUS
VdCreatePartition(_Inout_ PVD_STATE State, _In_ ULONG64 MemoryBytes, _Out_ PULONG PartitionId)
{
    KIRQL irql;
    PVD_PARTITION partition;

    if (MemoryBytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PartitionCount >= VD_MAX_PARTITIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    partition = &State->Partitions[State->PartitionCount++];
    RtlZeroMemory(partition, sizeof(*partition));
    partition->PartitionId = State->PartitionCount;
    partition->MemoryBytes = MemoryBytes;
    partition->PageSize = State->ForceSmallPages ? VdPageSmall : VdPageLarge;
    partition->Guid[0] = 0x1122334455667788ULL;    /* abstracted: a partition id */
    partition->Running = TRUE;
    *PartitionId = partition->PartitionId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_GuidTemplate;
    (VOID)g_ValuePoolForMbp;
    (VOID)g_ValueSkipSmallAlloc;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* GPA to SPA                                                        */
/* ------------------------------------------------------------------ */

/*
 * This is the whole of virtualisation memory: the guest's physical address means nothing until it is mapped onto real memory, and the mapping must be invalidated in the SLAT when
 * it changes. Large pages make the mapping cheaper and the invalidation coarser.
 */
static NTSTATUS
VdMapMemory(_Inout_ PVD_STATE State, _In_ ULONG PartitionId, _In_ ULONG64 GpaBase,
            _In_ ULONG64 Length, _Out_ PULONG MappingId)
{
    KIRQL irql;
    PVD_MAPPING mapping;
    ULONG i;
    BOOLEAN found = FALSE;

    if (Length == 0 || GpaBase == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->PartitionCount; i++) {
        if (State->Partitions[i].PartitionId == PartitionId) {
            found = TRUE;
            break;
        }
    }
    if (!found) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->MappingCount >= VD_MAX_MAPPINGS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mapping = &State->Mappings[State->MappingCount++];
    RtlZeroMemory(mapping, sizeof(*mapping));
    mapping->MappingId = State->MappingCount;
    mapping->PartitionId = PartitionId;
    mapping->GpaBase = GpaBase;
    mapping->SpaBase = State->SpaUsed;      /* abstracted allocator */
    mapping->Length = Length;
    if (State->Partitions[PartitionId - 1].PageSize == VdPageLarge) {
        mapping->LargePages = (ULONG)(Length / VD_LARGE_PAGE);
        if (mapping->LargePages == 0) {
            /* Too small for a large page: fall back, because a partial large page is not a thing. */
            mapping->SmallPages = (ULONG)(Length / VD_SMALL_PAGE);
        }
    } else {
        mapping->SmallPages = (ULONG)(Length / VD_SMALL_PAGE);
    }
    mapping->Valid = TRUE;
    State->SpaUsed += Length;
    State->Partitions[PartitionId - 1].Mappings++;
    *MappingId = mapping->MappingId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/*
 * An invalidation is not free: with large pages a single change may force the whole range to be re-walked.
 */
static NTSTATUS
VdInvalidateMapping(_Inout_ PVD_STATE State, _In_ ULONG MappingId)
{
    ULONG i;

    for (i = 0; i < State->MappingCount; i++) {
        PVD_MAPPING mapping = &State->Mappings[i];

        if (mapping->MappingId != MappingId || !mapping->Valid) {
            continue;
        }
        mapping->Valid = FALSE;
        State->Invalidations++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * DMA needs the reverse mapping - a device is given a system address and the driver must know which guest it belongs to. That is why the table is kept both ways.
 */
static NTSTATUS
VdRemapDma(_Inout_ PVD_STATE State, _In_ ULONG64 SpaAddress, _Out_ PULONG PartitionId)
{
    ULONG i;

    for (i = 0; i < State->MappingCount; i++) {
        PVD_MAPPING mapping = &State->Mappings[i];

        if (!mapping->Valid) {
            continue;
        }
        if (SpaAddress >= mapping->SpaBase && SpaAddress < mapping->SpaBase + mapping->Length) {
            *PartitionId = mapping->PartitionId;
            State->DmaRemaps++;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_UNSUCCESSFUL;     /* not a guest address at all */
}

/* ------------------------------------------------------------------ */
/* Freed memory                                                      */
/* ------------------------------------------------------------------ */

/*
 * A freed page may be given to a DIFFERENT guest, so not zeroing it leaks the previous tenant's data - which is why this is a switch, and why turning it off is a decision with a
 * security consequence rather than a performance preference.
 */
static VOID
VdFreePages(_Inout_ PVD_STATE State, _In_ ULONG PartitionId, _In_ ULONG PageCount)
{
    ULONG i;

    for (i = 0; i < State->PartitionCount; i++) {
        if (State->Partitions[i].PartitionId != PartitionId) {
            continue;
        }
        if (State->ZeroOnFree) {
            State->Partitions[i].ZeroedPages += PageCount;
            (VOID)g_ValueForceZeroOnFree;
        }
        State->Partitions[i].MemoryBytes -= (ULONG64)PageCount * VD_SMALL_PAGE;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Time                                                             */
/* ------------------------------------------------------------------ */

/*
 * During Modern Standby the host keeps running because it is only pretending to sleep, so a guest that followed the host clock would fire timers that should not fire. Freezing the
 * guest's clock makes the sleep invisible from inside.
 */
static NTSTATUS
VdSetTimeFrozen(_Inout_ PVD_STATE State, _In_ ULONG PartitionId, _In_ BOOLEAN Frozen,
                _In_ ULONG64 TicksToFreeze)
{
    ULONG i;

    for (i = 0; i < State->PartitionCount; i++) {
        PVD_PARTITION partition = &State->Partitions[i];

        if (partition->PartitionId != PartitionId) {
            continue;
        }
        if (Frozen) {
            partition->TimeFrozen = TRUE;
            partition->GuestTimeFrozen += TicksToFreeze;
            State->TimeFreezes++;
            (VOID)g_ValueFreezeTime;
            (VOID)g_ValueForceSmallPages;
        } else {
            partition->TimeFrozen = FALSE;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
VdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG partitionId = 0;
    ULONG mappingId = 0;
    ULONG ownerPartition = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vd, sizeof(g_Vd));
    KeInitializeSpinLock(&g_Vd.Lock);
    ExInitializeRundownProtection(&g_Vd.Rundown);
    g_Vd.ZeroOnFree = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vd.Self = deviceObject;

    /* A partition with two gigabytes, its memory mapped GPA to SPA, a reverse lookup for DMA, a page freed with zeroing, and the clock frozen for Modern Standby. */
    (VOID)VdCreatePartition(&g_Vd, 2ULL * 1024 * 1024 * 1024, &partitionId);
    (VOID)VdMapMemory(&g_Vd, partitionId, 0x100000, 2ULL * 1024 * 1024, &mappingId);
    (VOID)VdRemapDma(&g_Vd, 0x0, &ownerPartition);
    (VOID)VdInvalidateMapping(&g_Vd, mappingId);   /* a mapping change must be pushed into the SLAT */
    VdFreePages(&g_Vd, partitionId, 16);
    (VOID)VdSetTimeFrozen(&g_Vd, partitionId, TRUE, 5000);

    /* The hypervisor calls, the SLAT construction and the balloon protocol are GAPs: the VID interface is not published, so they are recorded rather than stubbed. */

    (VOID)g_ExoDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = VdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VdPassThrough;
    return STATUS_SUCCESS;
}
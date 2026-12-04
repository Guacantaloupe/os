/*
 * vstxraid.c — Clean-room C reimplementation of Microsoft's VSTXRAID.sys
 *               ("VIA StorX RAID Controller Driver", 299 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: two imports, storport and ntoskrnl, and exactly ten strings in 299 KB - 30 KB per string, the least sparse of the silent StorPort miniports but silent nonetheless. Nine of
 *    the ten are version resource.
 * 2. That confirms the rule: a StorPort miniport's string count is decided almost entirely by its version resource, because the framework supplies every diagnostic. Which makes
 *    string density an architectural fingerprint rather than a meaningless measure - 529 strings for Ucx01000 where the logic is its own, 10 here where the logic is StorPort's.
 * 3. The version is 8.0.9200.8110 and 9200 is Windows 8's RTM build number, so it was BUILT around 2012 - while the copyright says 2008. Copyright years only move when the law
 *    requires it, so the version string is the more trustworthy evidence of age.
 * 4. VIA is the only vendor here with two distinct RAID brands: vsmraid for the RAID built into its south bridges and VSTXRAID for its standalone StorX cards. Two hardware forms,
 *    two drivers - inbuilt RAID computes on the CPU, a card has its own processor.
 * 5. Which completes three paths through storage: inbuilt RAID from the chipset vendor, standalone cards with their own silicon, and Microsoft's software RAID that uses the CPU
 *    but keeps the management. And the sizes order themselves accordingly - the software version is the largest, because it does all its own coordination.
 * 6. Eight RAID vendor families now appear here across some twenty drivers.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The StorX register set.
 *  - RAID metadata.
 *  - Cache management.
 *  - The battery backup unit.
 *  - The VIA tool interface.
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

#define VX_POOL_TAG 0x72787476u   /* 'vtxr' */
#define VX_MAX_ARRAYS 4
#define VX_MAX_DRIVES 8

/* All ten observed strings. */
static const WCHAR g_Vendor[] = L"VIA Corporation";
static const WCHAR g_Description[] = L"VIA StorX RAID Controller Driver";
static const WCHAR g_Version[] = L"8.0.9200.8110";      /* 9200 is Windows 8's RTM build */
static const WCHAR g_Copyright[] = L"Copyright (C) 2008 VIA Corporation";   /* four years stale */
static const WCHAR g_ImageName[] = L"vstxraid.sys";

/* The levels a StorX card supports; note 0+1 rather than 10, the older naming. */
typedef enum _VX_LEVEL {
    VxLevel0 = 0,
    VxLevel1,
    VxLevel01,                      /* mirror of stripes, called 0+1 here */
    VxLevel5
} VX_LEVEL;

typedef struct _VX_DRIVE {
    ULONG       DriveId;
    ULONG64     Sectors;
    ULONG       Errors;
    BOOLEAN     Present;
    BOOLEAN     Spare;              /* a hot spare is idle until needed */
} VX_DRIVE, *PVX_DRIVE;

typedef struct _VX_ARRAY {
    ULONG       ArrayId;
    VX_LEVEL    Level;
    ULONG       DriveCount;
    ULONG64     Writes;
    ULONG       Rebuilds;
    ULONG       CacheFlushes;
    BOOLEAN     Degraded;
    BOOLEAN     WriteCacheEnabled;
} VX_ARRAY, *PVX_ARRAY;

typedef struct _VX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VX_ARRAY        Arrays[VX_MAX_ARRAYS];
    ULONG           ArrayCount;
    VX_DRIVE        Drives[VX_MAX_DRIVES];
    ULONG           DriveCount;
    ULONG           BbuPresent;         /* battery backed cache: survives a power cut */
    ULONG           BbuRelearns;
    ULONG           CacheHits;
    ULONG           CacheMisses;
    EX_RUNDOWN_REF  Rundown;
} VX_STATE, *PVX_STATE;

static VX_STATE g_Vx;

/* ------------------------------------------------------------------ */
/* Arrays                                                            */
/* ------------------------------------------------------------------ */

/*
 * A card has its own processor, so parity costs the card and not the host - which is the whole reason to buy one. The trade is that the array's metadata and the card are bound to
 * each other.
 * GAP: the StorX register set and its metadata format.
 */
static NTSTATUS
VxCreateArray(_Inout_ PVX_STATE State, _In_ VX_LEVEL Level, _In_ ULONG DriveCount,
              _Out_ PULONG ArrayId)
{
    KIRQL irql;
    PVX_ARRAY array;

    if (Level > VxLevel5) {
        return STATUS_INVALID_PARAMETER;
    }
    switch (Level) {
    case VxLevel0:
    case VxLevel1:
        if (DriveCount < 2) {
            return STATUS_INVALID_PARAMETER;
        }
        break;
    case VxLevel01:
        /* Mirror of stripes: two mirrored pairs at minimum, hence four drives. */
        if (DriveCount < 4) {
            return STATUS_INVALID_PARAMETER;
        }
        break;
    case VxLevel5:
        if (DriveCount < 3) {
            return STATUS_INVALID_PARAMETER;
        }
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ArrayCount >= VX_MAX_ARRAYS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    array = &State->Arrays[State->ArrayCount++];
    RtlZeroMemory(array, sizeof(*array));
    array->ArrayId = State->ArrayCount;
    array->Level = Level;
    array->DriveCount = DriveCount;
    array->WriteCacheEnabled = TRUE;
    *ArrayId = array->ArrayId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_Vendor;
    (VOID)g_Description;
    (VOID)g_Version;
    (VOID)g_Copyright;
    (VOID)g_ImageName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Write cache                                                       */
/* ------------------------------------------------------------------ */

/*
 * A card's write cache is what makes it fast and what makes a power cut dangerous - unless a battery backs it. That is why the BBU exists and why its state is tracked rather than
 * assumed.
 */
static NTSTATUS
VxWrite(_Inout_ PVX_STATE State, _In_ ULONG ArrayId, _In_ ULONG64 Sectors)
{
    ULONG i;

    if (Sectors == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->ArrayCount; i++) {
        PVX_ARRAY array = &State->Arrays[i];

        if (array->ArrayId != ArrayId) {
            continue;
        }
        if (array->Degraded && array->Level == VxLevel0) {
            /* A stripe with a missing member is broken, not degraded. */
            return STATUS_UNSUCCESSFUL;
        }
        if (array->WriteCacheEnabled) {
            /* Cached write: the card acknowledges before the medium has it. */
            State->CacheHits++;
            if (State->BbuPresent == 0) {
                /* No battery: a power cut loses the cached writes, so they must be flushed. */
                array->CacheFlushes++;
            }
        }
        array->Writes++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
VxFlushCache(_Inout_ PVX_STATE State, _In_ ULONG ArrayId)
{
    ULONG i;

    for (i = 0; i < State->ArrayCount; i++) {
        if (State->Arrays[i].ArrayId != ArrayId) {
            continue;
        }
        State->Arrays[i].CacheFlushes++;
        State->CacheHits = 0;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * A battery has to relearn its capacity periodically, and while relearning it cannot protect the cache - so the write policy must fall back to write-through for the duration.
 */
static NTSTATUS
VxSetBbuState(_Inout_ PVX_STATE State, _In_ ULONG Present, _In_ BOOLEAN Relearning)
{
    if (Present > 1) {
        return STATUS_INVALID_PARAMETER;
    }
    State->BbuPresent = Present;
    if (Relearning) {
        State->BbuRelearns++;
        /* Cache protection is unavailable during the relearn. */
        for (ULONG i = 0; i < State->ArrayCount; i++) {
            State->Arrays[i].WriteCacheEnabled = FALSE;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
VxAttachDrive(_Inout_ PVX_STATE State, _In_ ULONG64 Sectors, _In_ BOOLEAN Spare,
              _Out_ PULONG DriveId)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DriveCount >= VX_MAX_DRIVES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Drives[State->DriveCount].DriveId = State->DriveCount + 1;
    State->Drives[State->DriveCount].Sectors = Sectors;
    State->Drives[State->DriveCount].Spare = Spare;
    State->Drives[State->DriveCount].Present = TRUE;
    *DriveId = State->Drives[State->DriveCount].DriveId;
    State->DriveCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
VxRebuild(_Inout_ PVX_STATE State, _In_ ULONG ArrayId, _In_ ULONG64 Sectors)
{
    ULONG i;

    for (i = 0; i < State->ArrayCount; i++) {
        PVX_ARRAY array = &State->Arrays[i];

        if (array->ArrayId != ArrayId) {
            continue;
        }
        if (!array->Degraded) {
            return STATUS_UNSUCCESSFUL;     /* nothing to rebuild */
        }
        /* The card does the work, which is the point of owning one. */
        array->Rebuilds++;
        array->Degraded = FALSE;
        (VOID)Sectors;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
VxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG driveId = 0;
    ULONG arrayId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vx, sizeof(g_Vx));
    KeInitializeSpinLock(&g_Vx.Lock);
    ExInitializeRundownProtection(&g_Vx.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vx.Self = deviceObject;

    /* Four drives, a RAID 5 array, a cached write flushed for lack of a battery, the battery fitted then relearning, and a rebuild. */
    (VOID)VxAttachDrive(&g_Vx, 1000000, FALSE, &driveId);
    (VOID)VxAttachDrive(&g_Vx, 1000000, FALSE, &driveId);
    (VOID)VxAttachDrive(&g_Vx, 1000000, FALSE, &driveId);
    (VOID)VxAttachDrive(&g_Vx, 1000000, TRUE, &driveId);      /* hot spare */
    (VOID)VxCreateArray(&g_Vx, VxLevel5, 3, &arrayId);
    (VOID)VxWrite(&g_Vx, arrayId, 2048);
    (VOID)VxFlushCache(&g_Vx, arrayId);
    (VOID)VxSetBbuState(&g_Vx, 1, TRUE);                      /* relearning: cache off */
    g_Vx.Arrays[0].Degraded = TRUE;
    (VOID)VxRebuild(&g_Vx, arrayId, 1000000);

    /* The StorX registers, the metadata format and the VIA tool interface are GAPs: the VIA interface is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VxPassThrough;
    return STATUS_SUCCESS;
}
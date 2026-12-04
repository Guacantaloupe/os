/*
 * 3ware.c — Clean-room C reimplementation of LSI's 3ware.sys
 *            ("LSI 3ware SCSI Storport Driver", 106 KB, 5.01.00.051)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "LSI 3ware SCSI Storport Driver"; two DLLs - storport and ntoskrnl; version
 *    5.01.00.051, "Copyright (c) 2011 LSI". The string table also carries WindowsBlue, which is Windows 8.1's
 *    development codename - the first time a Windows codename has appeared in a driver in this project.
 * 2. The TwTrace family is the most complete log taxonomy here: twenty categories crossing three axes - levels
 *    (Error, Warn, Info, Debug), the command path (Scsi, Poll, Post, Resp, Pend, Timer, State, Sense), management
 *    (Cmon Log and Data for the controller monitor) and the API layer (ApiCtrl, ApiInfo, ApiData, ApiPass). Pend and
 *    Resp track queue entry and completion; Sense tracks SCSI error codes.
 * 3. That volume of instrumentation is proportional to the difficulty of the problem. A RAID driver sits where it can
 *    least afford to be wrong and is hardest to diagnose: it is the first line of defence for data, and the SAME
 *    symptom - an I/O error - can come from a disk, the controller, its cache, firmware, a cable or the driver. Twenty
 *    categories are what it takes to tell those six apart. Observability investment tracks troubleshooting difficulty.
 * 4. 3ware matters historically as the company that created the hardware SATA RAID card category: before it, SATA RAID
 *    ran on chipset software, and 3ware put the RAID engine on a card. It was later absorbed by AMCC and then LSI, and
 *    the 10k string points at the 10000-series controllers.
 * 5. Five storage controller drivers from one company's four product lines are now covered: percsas3i, megasas2i and
 *    megasas35i for MegaRAID, mpi3drvi for MPI 3.0 and SAS-4, lsi_sas for Fusion-MPT as a plain HBA, and this for
 *    3ware hardware RAID.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The controller command format (APL).
 *  - RAID volume management.
 *  - Cache policy.
 *  - How the tracing is implemented.
 *  - The WMI class definitions.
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

#define TW_POOL_TAG 0x72617733u   /* '3war' */
#define TW_MAX_UNITS 4
#define TW_MAX_DRIVES 8
#define TW_TRACE_CATEGORIES 20

/* Observed strings. */
static const WCHAR g_ProductName[] = L"LSI 3ware RAID Controller";
static const WCHAR g_ControllerFamily[] = L"3ware10k";
static const WCHAR g_WindowsBlue[] = L"WindowsBlue";

/* The twenty trace categories, kept because the taxonomy IS the finding. */
static const WCHAR *const g_TraceCategories[TW_TRACE_CATEGORIES] = {
    L"TwTraceError", L"TwTraceWarn", L"TwTraceInfo", L"TwTraceDebug",
    L"TwTraceScsi", L"TwTracePoll", L"TwTracePost", L"TwTraceResp",
    L"TwTracePend", L"TwTraceTimer", L"TwTraceState", L"TwTraceSense",
    L"TwTraceCmonLog", L"TwTraceCmonData", L"TwTraceTBD",
    L"TwTraceWMI", L"TwTraceApiCtrl", L"TwTraceApiInfo", L"TwTraceApiData",
    L"TwTraceApiPass"
};

/* A RAID unit: what the OS sees as one disk. */
typedef struct _TW_UNIT {
    ULONG       UnitId;
    ULONG       RaidLevel;          /* 0, 1, 5, 6, 10, 50 */
    ULONG       MemberCount;
    ULONG64     CapacityInSectors;
    ULONG       StripeSizeKb;
    BOOLEAN     Degraded;
    BOOLEAN     WriteCacheEnabled;
} TW_UNIT, *PTW_UNIT;

/* A physical drive behind a unit. */
typedef struct _TW_DRIVE {
    ULONG       PortNumber;         /* 3ware calls them ports */
    ULONG       UnitId;
    ULONG64     SizeInSectors;
    ULONG       SmartWarnings;
    ULONG       LinkErrors;
    BOOLEAN     Online;
} TW_DRIVE, *PTW_DRIVE;

typedef struct _TW_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    TW_UNIT         Units[TW_MAX_UNITS];
    ULONG           UnitCount;
    TW_DRIVE        Drives[TW_MAX_DRIVES];
    ULONG           DriveCount;
    ULONG           TraceEnabled[TW_TRACE_CATEGORIES];
    ULONG           TraceEvents;
    ULONG           Commands;
    ULONG           SenseErrors;
    BOOLEAN         AplSupported;   /* ATA pass-through: 3ware speaks ATA to its drives */
    EX_RUNDOWN_REF  Rundown;
} TW_STATE, *PTW_STATE;

static TW_STATE g_Tw;

/* ------------------------------------------------------------------ */
/* Units                                                             */
/* ------------------------------------------------------------------ */

/*
 * A degraded unit is the whole reason the trace taxonomy exists: the upper layer has to be told the array is running on
 * fewer members, and the DIAGNOSIS of why needs the categories.
 * GAP: the controller's unit management commands.
 */
static NTSTATUS
TwAddUnit(_Inout_ PTW_STATE State, _In_ ULONG RaidLevel, _In_ ULONG MemberCount,
          _In_ ULONG64 CapacityInSectors, _In_ ULONG StripeSizeKb, _Out_ PULONG UnitId)
{
    KIRQL irql;
    PTW_UNIT unit;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->UnitCount >= TW_MAX_UNITS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    unit = &State->Units[State->UnitCount++];
    RtlZeroMemory(unit, sizeof(*unit));
    unit->UnitId = State->UnitCount;
    unit->RaidLevel = RaidLevel;
    unit->MemberCount = MemberCount;
    unit->CapacityInSectors = CapacityInSectors;
    unit->StripeSizeKb = StripeSizeKb;
    unit->WriteCacheEnabled = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *UnitId = unit->UnitId;
    (VOID)g_ProductName;
    return STATUS_SUCCESS;
}

static NTSTATUS
TwAddDrive(_Inout_ PTW_STATE State, _In_ ULONG PortNumber, _In_ ULONG UnitId,
           _In_ ULONG64 SizeInSectors)
{
    KIRQL irql;
    PTW_DRIVE drive;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DriveCount >= TW_MAX_DRIVES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    drive = &State->Drives[State->DriveCount++];
    RtlZeroMemory(drive, sizeof(*drive));
    drive->PortNumber = PortNumber;
    drive->UnitId = UnitId;
    drive->SizeInSectors = SizeInSectors;
    drive->Online = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Degradation                                                       */
/* ------------------------------------------------------------------ */

/*
 * A failed member does not fail the unit - it degrades it, and the array keeps serving from the survivors. Detecting
 * that and reporting it is the driver's most important job, because a RAID 5 that silently lost two members is data
 * loss in progress.
 */
static NTSTATUS
TwMarkDriveFailed(_Inout_ PTW_STATE State, _In_ ULONG PortNumber)
{
    ULONG i;
    ULONG j;

    for (i = 0; i < State->DriveCount; i++) {
        PTW_DRIVE drive = &State->Drives[i];

        if (drive->PortNumber != PortNumber || !drive->Online) {
            continue;
        }
        drive->Online = FALSE;

        /* Find the unit and mark it degraded, then check whether it can still survive. */
        for (j = 0; j < State->UnitCount; j++) {
            PTW_UNIT unit = &State->Units[j];
            ULONG survivors = 0;
            ULONG k;

            if (unit->UnitId != drive->UnitId) {
                continue;
            }
            unit->Degraded = TRUE;
            for (k = 0; k < State->DriveCount; k++) {
                if (State->Drives[k].UnitId == unit->UnitId && State->Drives[k].Online) {
                    survivors++;
                }
            }
            /* Below this point the unit cannot reconstruct anything. */
            if (survivors < unit->MemberCount && unit->RaidLevel == 0) {
                return STATUS_UNSUCCESSFUL;     /* a stripe with no redundancy is gone */
            }
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

/*
 * 3ware's controllers sit between the SCSI world above and ATA drives below, so commands come down as SCSI CDBs and go
 * out to the drives as ATA, which is what ATA pass-through exists for. Getting that translation wrong produces sense
 * data that lies about the cause.
 */
static NTSTATUS
TwQueueCommand(_Inout_ PTW_STATE State, _In_ ULONG UnitId, _In_ UCHAR ScsiOpcode)
{
    ULONG i;

    for (i = 0; i < State->UnitCount; i++) {
        if (State->Units[i].UnitId != UnitId) {
            continue;
        }
        if (!State->AplSupported) {
            State->SenseErrors++;
            return STATUS_UNSUCCESSFUL;     /* cannot translate to ATA */
        }
        State->Commands++;
        (VOID)ScsiOpcode;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Tracing                                                           */
/* ------------------------------------------------------------------ */

/*
 * Twenty categories, and the reason is that a single symptom - an I/O error - can come from a disk, the controller, its
 * cache, firmware, a cable or this driver. Turning them into one log line would make the six indistinguishable.
 */
static NTSTATUS
TwTrace(_Inout_ PTW_STATE State, _In_ ULONG CategoryIndex)
{
    if (CategoryIndex >= TW_TRACE_CATEGORIES) {
        return STATUS_INVALID_PARAMETER;
    }
    State->TraceEnabled[CategoryIndex]++;
    State->TraceEvents++;
    (VOID)g_TraceCategories[CategoryIndex];
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TwPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG unitId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Tw, sizeof(g_Tw));
    KeInitializeSpinLock(&g_Tw.Lock);
    ExInitializeRundownProtection(&g_Tw.Rundown);
    g_Tw.AplSupported = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Tw.Self = deviceObject;

    /* A RAID 5 unit with three members, one of which fails: degraded, still serving. */
    (VOID)TwAddUnit(&g_Tw, 5, 3, 2147483648ULL, 64, &unitId);
    (VOID)TwAddDrive(&g_Tw, 0, unitId, 1073741824ULL);
    (VOID)TwAddDrive(&g_Tw, 1, unitId, 1073741824ULL);
    (VOID)TwAddDrive(&g_Tw, 2, unitId, 1073741824ULL);

    (VOID)TwQueueCommand(&g_Tw, unitId, 0x28);
    (VOID)TwMarkDriveFailed(&g_Tw, 1);      /* degraded, not dead */
    (VOID)TwTrace(&g_Tw, 11);               /* TwTraceSense */

    (VOID)g_ControllerFamily;
    (VOID)g_WindowsBlue;

    /* The StorPort miniport registration and the WMI classes are GAPs: storport.h and wmilib.h are not in this header
     * set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TwPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TwPassThrough;
    return STATUS_SUCCESS;
}
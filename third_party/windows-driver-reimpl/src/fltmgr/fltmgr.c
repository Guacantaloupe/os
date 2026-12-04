/*
 * fltmgr.c — Clean-room C reimplementation of Microsoft's FltMgr.sys
 *              ("Microsoft Filesystem Filter Manager", 591 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Filesystem Filter Manager"; two DLLs - ntoskrnl and HAL. Strings include ALTITUDE, INSTANCES, DEFAULTINSTANCE,
 *    \mailslot and the bucket counters.
 * 2. This is the host of every minifilter, and this project has done a dozen of them - luafv, wcifs, cldflt, storqosflt, filecrypt, bttflt, the three
 *    App-V filters, bfs, MRxDAV and more. All of them depend on this one framework, which makes it the most depended-upon driver here, ahead of
 *    rdbss with five redirectors and storport with eight RAID drivers.
 * 3. ALTITUDE is the central concept: a string whose numeric value decides the order of filters stacked on the same file, with reserved bands - 360000
 *    for activity monitors, 320000 for encryption, 260000 for compression, 180000 for virtualisation, 130000 for cloud. Getting the altitude wrong
 *    stacks encryption and compression the wrong way round and corrupts data, so it is protocol rather than configuration.
 * 4. INSTANCES and DEFAULTINSTANCE explain the per-volume model: a filter's attachment to one volume is an instance, and the default decides whether
 *    it attaches automatically. That is precisely the mechanism behind AppvStrm's deliberate refusal to attach by default - the design decision one
 *    driver makes visible is implemented by these two values in the framework.
 * 5. MinEntriesFlushed and MaxEntriesStored are the bucket-index counters again, for the SIXTH time in this project, after afunix, spaceparser,
 *    wimmount and fse. Six unrelated domains is as strong a confirmation as this project can offer that the construct is a generic kernel facility.
 *    Here it most likely caches file names, since FltMgr must produce a path when there is no file object to ask.
 * 6. \mailslot appears for the fourth time, after bowser broadcasting browse lists, RDPDR announcing device changes and MRxDAV announcing file changes.
 *    Four scenarios, one mechanism, which says mailslots survive because simple one-to-many notification keeps being needed.
 * 7. Why altitudes are strings with reserved bands is worth noting: strings suit registry storage and keep leading zeros; bands let Microsoft reserve
 *    the hierarchy while vendors arrange themselves freely within a band. The cost is that two vendors choosing the same number have undefined
 *    ordering, which is why altitudes are allocated on request - a governance problem wearing technical clothes.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Callback dispatch.
 *  - Context lifetimes.
 *  - Request re-issue.
 *  - The I/O manager interface.
 *  - Altitude parsing and validation.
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

#define FL_POOL_TAG 0x746d6c66u   /* 'flmt' */
#define FL_MAX_FILTERS 8
#define FL_MAX_INSTANCES 8
#define FL_MAX_BUCKETS 8

/* Observed strings. */
static const WCHAR g_ValueAltitude[] = L"ALTITUDE";
static const WCHAR g_ValueInstances[] = L"INSTANCES";
static const WCHAR g_ValueDefaultInstance[] = L"DEFAULTINSTANCE";
static const WCHAR g_DataStream[] = L":$DATA";
static const WCHAR g_MailslotPath[] = L"\\mailslot";
static const WCHAR g_ServicesKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\FltMgr\\OneSettings\\";
static const WCHAR g_ValueMinFlushed[] = L"MinEntriesFlushed";
static const WCHAR g_ValueMaxStored[] = L"MaxEntriesStored";
static const WCHAR g_ValueCountersEnabled[] = L"CountersEnabled";

/* The reserved altitude bands; the number IS the architecture. */
typedef enum _FL_BAND {
    FlBandTop = 0,                 /* 420000+: last to see a request */
    FlBandActivityMonitor,         /* 360000-389999: antivirus */
    FlBandEncryption,              /* 320000-329999 */
    FlBandCompression,             /* 260000-269999 */
    FlBandVirtualization,          /* 180000-189999 */
    FlBandCloud,                   /* 130000-139999 */
    FlBandPhysicalDisk             /* 40000-49999: first to see it */
} FL_BAND;

typedef struct _FL_FILTER {
    ULONG       FilterId;
    ULONG       Altitude;
    FL_BAND     Band;
    ULONG       Order;             /* resolved position in the stack */
    ULONG       CallbacksRegistered;
    ULONG       RequestsSeen;
    BOOLEAN     Loaded;
    BOOLEAN     AutoAttach;        /* DEFAULTINSTANCE */
} FL_FILTER, *PFL_FILTER;

typedef struct _FL_INSTANCE {
    ULONG       InstanceId;
    ULONG       FilterId;
    ULONG       VolumeId;
    BOOLEAN     Attached;
} FL_INSTANCE, *PFL_INSTANCE;

/* The bucket index, seen five times before in this project. */
typedef struct _FL_BUCKET {
    ULONG       Key;
    ULONG       Value;
    BOOLEAN     InUse;
} FL_BUCKET, *PFL_BUCKET;

typedef struct _FL_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    FL_FILTER       Filters[FL_MAX_FILTERS];
    ULONG           FilterCount;
    FL_INSTANCE     Instances[FL_MAX_INSTANCES];
    ULONG           InstanceCount;
    FL_BUCKET       Buckets[FL_MAX_BUCKETS];
    ULONG           BucketLimitReached;
    ULONG           EntriesFlushed;
    ULONG           MaxEntriesStored;
    ULONG           MailslotBroadcasts;
    ULONG           AltitudeConflicts;
    EX_RUNDOWN_REF  Rundown;
} FL_STATE, *PFL_STATE;

static FL_STATE g_Fl;

/* ------------------------------------------------------------------ */
/* Altitude                                                          */
/* ------------------------------------------------------------------ */

/*
 * The band decides what a filter may sit between. Encryption must sit above compression and below the activity monitor, so a wrong altitude is not a
 * preference - it is data corruption waiting for the first compressed, encrypted file.
 */
static FL_BAND
FlBandFromAltitude(_In_ ULONG Altitude)
{
    if (Altitude >= 420000) { return FlBandTop; }
    if (Altitude >= 360000) { return FlBandActivityMonitor; }
    if (Altitude >= 320000) { return FlBandEncryption; }
    if (Altitude >= 260000) { return FlBandCompression; }
    if (Altitude >= 180000) { return FlBandVirtualization; }
    if (Altitude >= 130000) { return FlBandCloud; }
    return FlBandPhysicalDisk;
}

/*
 * Load order is resolved by altitude, which is the whole point of the value. Two filters claiming the same altitude leave the order undefined - the
 * reason altitudes are allocated centrally rather than picked.
 * GAP: reading the service keys and parsing the altitude strings.
 */
static NTSTATUS
FlLoadFilter(_Inout_ PFL_STATE State, _In_ ULONG Altitude, _In_ BOOLEAN AutoAttach,
             _Out_ PULONG FilterId)
{
    KIRQL irql;
    PFL_FILTER filter;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < State->FilterCount; i++) {
        if (State->Filters[i].Loaded && State->Filters[i].Altitude == Altitude) {
            /* Duplicate altitude: the ordering between the two is undefined. */
            State->AltitudeConflicts++;
        }
    }
    if (State->FilterCount >= FL_MAX_FILTERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    filter = &State->Filters[State->FilterCount++];
    RtlZeroMemory(filter, sizeof(*filter));
    filter->FilterId = State->FilterCount;
    filter->Altitude = Altitude;
    filter->Band = FlBandFromAltitude(Altitude);
    filter->AutoAttach = AutoAttach;
    filter->Loaded = TRUE;
    *FilterId = filter->FilterId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueAltitude;
    (VOID)g_ServicesKey;
    return STATUS_SUCCESS;
}

/*
 * The stack is ordered lowest altitude first, so a physical-disk filter sees a request before the activity monitor does.
 */
static NTSTATUS
FlOrderStack(_Inout_ PFL_STATE State)
{
    ULONG i;
    ULONG j;

    /* Insertion sort by altitude: the stack is small and this makes the ordering explicit. */
    for (i = 1; i < State->FilterCount; i++) {
        FL_FILTER key = State->Filters[i];
        j = i;
        while (j > 0 && State->Filters[j - 1].Altitude > key.Altitude) {
            State->Filters[j] = State->Filters[j - 1];
            j--;
        }
        State->Filters[j] = key;
    }
    for (i = 0; i < State->FilterCount; i++) {
        State->Filters[i].Order = i;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Instances                                                         */
/* ------------------------------------------------------------------ */

/*
 * A filter's attachment to one volume is an instance. DEFAULTINSTANCE decides whether it attaches automatically - which is exactly the mechanism behind
 * a driver that deliberately requires an explicit attach call.
 */
static NTSTATUS
FlAttachInstance(_Inout_ PFL_STATE State, _In_ ULONG FilterId, _In_ ULONG VolumeId,
                 _In_ BOOLEAN ExplicitRequest, _Out_ PULONG InstanceId)
{
    KIRQL irql;
    PFL_INSTANCE instance;
    PFL_FILTER filter = NULL;
    ULONG i;

    for (i = 0; i < State->FilterCount; i++) {
        if (State->Filters[i].FilterId == FilterId) {
            filter = &State->Filters[i];
            break;
        }
    }
    if (filter == NULL || !filter->Loaded) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Not auto-attaching filters need an explicit request for every volume. */
    if (!filter->AutoAttach && !ExplicitRequest) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->InstanceCount >= FL_MAX_INSTANCES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    instance = &State->Instances[State->InstanceCount++];
    RtlZeroMemory(instance, sizeof(*instance));
    instance->InstanceId = State->InstanceCount;
    instance->FilterId = FilterId;
    instance->VolumeId = VolumeId;
    instance->Attached = TRUE;
    *InstanceId = instance->InstanceId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueInstances;
    (VOID)g_ValueDefaultInstance;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

/*
 * A request walks the stack from the lowest altitude upward, each filter given the chance to inspect, modify or re-issue it. The order is the entire
 * safety argument, which is why altitude is not a tuning knob.
 */
static NTSTATUS
FlDispatch(_Inout_ PFL_STATE State, _In_ ULONG VolumeId, _In_ ULONG RequestKind)
{
    ULONG i;

    for (i = 0; i < State->FilterCount; i++) {
        PFL_FILTER filter = &State->Filters[i];
        BOOLEAN attached = FALSE;

        if (!filter->Loaded) {
            continue;
        }
        for (ULONG k = 0; k < State->InstanceCount; k++) {
            if (State->Instances[k].FilterId == filter->FilterId &&
                State->Instances[k].VolumeId == VolumeId &&
                State->Instances[k].Attached) {
                attached = TRUE;
                break;
            }
        }
        if (!attached) {
            continue;                   /* not on this volume: skip it entirely */
        }
        if (filter->CallbacksRegistered == 0) {
            continue;                   /* loaded but not interested in this operation */
        }
        filter->RequestsSeen++;
        (VOID)RequestKind;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
FlRegisterCallback(_Inout_ PFL_STATE State, _In_ ULONG FilterId, _In_ ULONG CallbackKind)
{
    ULONG i;

    for (i = 0; i < State->FilterCount; i++) {
        if (State->Filters[i].FilterId != FilterId) {
            continue;
        }
        if (!State->Filters[i].Loaded) {
            return STATUS_UNSUCCESSFUL;
        }
        State->Filters[i].CallbacksRegistered++;
        (VOID)CallbackKind;
        (VOID)g_DataStream;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Name cache                                                        */
/* ------------------------------------------------------------------ */

/*
 * The bucket index caches something FltMgr must produce without a file object - names. Sixth appearance of this construct in the project, and bounded
 * for the usual reason.
 */
static NTSTATUS
FlCacheName(_Inout_ PFL_STATE State, _In_ ULONG Key, _In_ ULONG Value)
{
    ULONG i;

    for (i = 0; i < FL_MAX_BUCKETS; i++) {
        if (State->Buckets[i].InUse && State->Buckets[i].Key == Key) {
            State->Buckets[i].Value = Value;    /* refresh, do not duplicate */
            return STATUS_SUCCESS;
        }
    }
    for (i = 0; i < FL_MAX_BUCKETS; i++) {
        if (!State->Buckets[i].InUse) {
            State->Buckets[i].Key = Key;
            State->Buckets[i].Value = Value;
            State->Buckets[i].InUse = TRUE;
            return STATUS_SUCCESS;
        }
    }
    /* Bounded: flush rather than grow. */
    State->BucketLimitReached++;
    State->EntriesFlushed++;
    for (i = 0; i < FL_MAX_BUCKETS; i++) {
        State->Buckets[i].InUse = FALSE;
    }
    State->Buckets[0].Key = Key;
    State->Buckets[0].Value = Value;
    State->Buckets[0].InUse = TRUE;
    (VOID)g_ValueMinFlushed;
    (VOID)g_ValueMaxStored;
    (VOID)g_ValueCountersEnabled;
    return STATUS_SUCCESS;
}

static VOID
FlBroadcast(_Inout_ PFL_STATE State, _In_ ULONG EventKind)
{
    State->MailslotBroadcasts++;
    (VOID)g_MailslotPath;
    (VOID)EventKind;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
FlPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG filterId = 0;
    ULONG instanceId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Fl, sizeof(g_Fl));
    KeInitializeSpinLock(&g_Fl.Lock);
    ExInitializeRundownProtection(&g_Fl.Rundown);
    g_Fl.MaxEntriesStored = FL_MAX_BUCKETS;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Fl.Self = deviceObject;

    /* An antivirus filter and an encryption filter load; altitude sorts them; one attaches and the request walks the stack. */
    (VOID)FlLoadFilter(&g_Fl, 320000 /* encryption */, TRUE, &filterId);
    (VOID)FlRegisterCallback(&g_Fl, filterId, 1);
    (VOID)FlLoadFilter(&g_Fl, 360000 /* activity monitor */, TRUE, &filterId);
    (VOID)FlRegisterCallback(&g_Fl, filterId, 1);
    (VOID)FlOrderStack(&g_Fl);
    (VOID)FlAttachInstance(&g_Fl, filterId, 1, FALSE, &instanceId);
    (VOID)FlDispatch(&g_Fl, 1, 1 /* create */);
    (VOID)FlCacheName(&g_Fl, 42, 7);
    FlBroadcast(&g_Fl, 1 /* filter loaded */);

    /* The callback dispatch, the re-issue path and the context lifetimes are GAPs: fltmgr.h is not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = FlPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = FlPassThrough;
    return STATUS_SUCCESS;
}
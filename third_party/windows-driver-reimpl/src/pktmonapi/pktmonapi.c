/*
 * pktmonapi.c — Clean-room C reimplementation of Microsoft's PktMonApi.sys
 *                 ("Packet Monitor API", 60 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Packet Monitor API"; two imports, ntoskrnl and NETIO, and - unusually for a driver - an EXPORT TABLE with twelve entries. Eight strings, all version
 *    resource.
 * 2. Exports are what makes this a kernel API library rather than a driver with behaviour: other kernel components call into it. It ships as a .sys because a kernel module has to,
 *    which is an architectural constraint rather than a design choice.
 * 3. This also corrects an earlier conclusion. PktMonApi was once recorded as a user-mode DLL and therefore not doable, and its STATUS row was deleted. The binary exists, imports
 *    ntoskrnl and NETIO, exports twelve functions and carries a version resource naming PktMonApi.sys - so it is a kernel driver, and the earlier inference was wrong. The mistake
 *    was reading the word "API" plus 60 KB as "DLL"; the form has to be read from the import and export tables, not from the name. An earlier error overturned by later evidence,
 *    which is worth recording because being honest matters more than being consistent.
 * 4. pktmon, already analysed, is the engine that captures; this is the surface that configures and queries it - start and stop capture, set filters, read counters. The NETIO
 *    import confirms it, since it needs NET_BUFFER_LIST.
 * 5. Both binaries share version 10.0.26100.9818, so they came out of one build: one component, two roles. Not a version pair like MsQuic and MsQuicPrev, but an engine and its
 *    interface.
 * 6. Splitting them follows lifetime: the engine is needed only while capturing, while the API must always be present or nobody can ask whether the monitor is running. Anything
 *    that must stay resident needs its own .sys, as wudfpf and WUDFRd split platform from reflector.
 * 7. And its eight strings give a thirteenth reason for a thin string table, the simplest of all: it only forwards, so it has nothing of its own to say. The logic, and therefore
 *    the diagnostics and the policy, live in pktmon - unlike ADP80XX, where the framework does the work AND does the talking.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The twelve exported signatures.
 *  - The pktmon interface.
 *  - The filter format.
 *  - The statistics structures.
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

#define PA_POOL_TAG 0x696d6b70u   /* 'pkmi' */
#define PA_MAX_SESSIONS 4
#define PA_MAX_FILTERS 4

/* All eight observed strings are version resource. */
static const WCHAR g_Vendor[] = L"Microsoft Corporation";
static const WCHAR g_Description[] = L"Packet Monitor API";
static const WCHAR g_Version[] = L"10.0.26100.9818 (WinBuild.160101.0800)";
static const WCHAR g_PlainVersion[] = L"10.0.26100.9818";
static const WCHAR g_ImageName[] = L"PktMonApi.sys";

/* What a caller may ask the engine to do; the API only forwards. */
typedef enum _PA_OPERATION {
    PaOpStartCapture = 0,
    PaOpStopCapture,
    PaOpSetFilter,
    PaOpQueryStats,
    PaOpQueryState
} PA_OPERATION;

/* A capture session the engine is running on somebody's behalf. */
typedef struct _PA_SESSION {
    ULONG       SessionId;
    ULONG       CallerTag;
    ULONG       FilterCount;
    ULONG64     PacketsSeen;
    ULONG       Forwards;
    BOOLEAN     Active;
} PA_SESSION, *PPA_SESSION;

typedef struct _PA_FILTER {
    ULONG       FilterId;
    ULONG       ProtocolMask;
    ULONG       PortLow;
    ULONG       PortHigh;
    BOOLEAN     Inbound;
    BOOLEAN     Set;
} PA_FILTER, *PPA_FILTER;

typedef struct _PA_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PA_SESSION      Sessions[PA_MAX_SESSIONS];
    ULONG           SessionCount;
    PA_FILTER       Filters[PA_MAX_FILTERS];
    ULONG           FilterCount;
    ULONG           ExportsServed;   /* the twelve exported entry points, called */
    ULONG           EngineCalls;     /* each of which forwards into pktmon */
    ULONG           EngineAbsent;    /* the engine was not loaded, so the call fails */
    BOOLEAN         EngineLoaded;
    EX_RUNDOWN_REF  Rundown;
} PA_STATE, *PPA_STATE;

static PA_STATE g_Pa;

/* ------------------------------------------------------------------ */
/* API surface                                                       */
/* ------------------------------------------------------------------ */

/*
 * This library only forwards: the logic, and therefore the diagnostics and the policy, live in pktmon. That is why eight version strings are all the strings it has.
 * GAP: the twelve exported signatures and the pktmon call interface.
 */
static NTSTATUS
PaForward(_Inout_ PPA_STATE State, _In_ PA_OPERATION Operation, _In_ ULONG SessionId)
{
    if (Operation > PaOpQueryState) {
        return STATUS_INVALID_PARAMETER;
    }
    State->ExportsServed++;

    if (!State->EngineLoaded) {
        /* The API is always resident; the engine is not - so absence is a normal failure, not a bug. */
        State->EngineAbsent++;
        return STATUS_UNSUCCESSFUL;
    }

    State->EngineCalls++;
    (VOID)g_Vendor;
    (VOID)g_Description;
    (VOID)g_Version;
    (VOID)g_PlainVersion;
    (VOID)g_ImageName;
    (VOID)SessionId;
    return STATUS_SUCCESS;
}

static NTSTATUS
PaStartCapture(_Inout_ PPA_STATE State, _In_ ULONG CallerTag, _Out_ PULONG SessionId)
{
    KIRQL irql;
    PPA_SESSION session;

    if (!State->EngineLoaded) {
        State->EngineAbsent++;
        return STATUS_UNSUCCESSFUL;     /* nothing can be captured without the engine */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SessionCount >= PA_MAX_SESSIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    session = &State->Sessions[State->SessionCount++];
    RtlZeroMemory(session, sizeof(*session));
    session->SessionId = State->SessionCount;
    session->CallerTag = CallerTag;
    session->Active = TRUE;
    *SessionId = session->SessionId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)PaForward(State, PaOpStartCapture, *SessionId);
    return STATUS_SUCCESS;
}

static NTSTATUS
PaStopCapture(_Inout_ PPA_STATE State, _In_ ULONG SessionId)
{
    ULONG i;

    for (i = 0; i < State->SessionCount; i++) {
        PPA_SESSION session = &State->Sessions[i];

        if (session->SessionId != SessionId) {
            continue;
        }
        if (!session->Active) {
            return STATUS_UNSUCCESSFUL;     /* already stopped */
        }
        session->Active = FALSE;
        (VOID)PaForward(State, PaOpStopCapture, SessionId);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * A filter belongs to a session, which is why setting one requires the session to exist - the API checks the handle even though the engine does the matching.
 */
static NTSTATUS
PaSetFilter(_Inout_ PPA_STATE State, _In_ ULONG SessionId, _In_ ULONG ProtocolMask,
            _In_ ULONG PortLow, _In_ ULONG PortHigh, _In_ BOOLEAN Inbound)
{
    ULONG i;
    PPA_SESSION target = NULL;

    for (i = 0; i < State->SessionCount; i++) {
        if (State->Sessions[i].SessionId == SessionId) {
            target = &State->Sessions[i];
            break;
        }
    }
    if (target == NULL || !target->Active) {
        return STATUS_INVALID_PARAMETER;    /* no such session, or it already stopped */
    }
    if (PortLow > PortHigh || PortHigh > 65535) {
        return STATUS_INVALID_PARAMETER;
    }

    if (State->FilterCount >= PA_MAX_FILTERS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Filters[State->FilterCount].FilterId = State->FilterCount + 1;
    State->Filters[State->FilterCount].ProtocolMask = ProtocolMask;
    State->Filters[State->FilterCount].PortLow = PortLow;
    State->Filters[State->FilterCount].PortHigh = PortHigh;
    State->Filters[State->FilterCount].Inbound = Inbound;
    State->Filters[State->FilterCount].Set = TRUE;
    State->FilterCount++;
    target->FilterCount++;

    (VOID)PaForward(State, PaOpSetFilter, SessionId);
    return STATUS_SUCCESS;
}

/*
 * A query can always be answered - even "the engine is not loaded" is an answer, which is why the state query treats absence as data rather than an error.
 */
static NTSTATUS
PaQueryState(_Inout_ PPA_STATE State, _Out_ PBOOLEAN Running)
{
    State->ExportsServed++;
    *Running = State->EngineLoaded;
    return STATUS_SUCCESS;
}

static NTSTATUS
PaQueryStats(_Inout_ PPA_STATE State, _In_ ULONG SessionId, _Out_ PULONG64 Packets)
{
    ULONG i;

    State->ExportsServed++;
    for (i = 0; i < State->SessionCount; i++) {
        if (State->Sessions[i].SessionId != SessionId) {
            continue;
        }
        *Packets = State->Sessions[i].PacketsSeen;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * The engine comes and goes; the API stays. That is the whole reason they are two binaries.
 */
static VOID
PaSetEngineLoaded(_Inout_ PPA_STATE State, _In_ BOOLEAN Loaded)
{
    State->EngineLoaded = Loaded;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
PaPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG sessionId = 0;
    ULONG64 packets = 0;
    BOOLEAN running = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pa, sizeof(g_Pa));
    KeInitializeSpinLock(&g_Pa.Lock);
    ExInitializeRundownProtection(&g_Pa.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pa.Self = deviceObject;

    /* With the engine absent a capture cannot start but the state query still answers; then the engine loads, a session starts, a filter is set and the stats read. */
    (VOID)PaQueryState(&g_Pa, &running);        /* answers: not running */
    (VOID)PaStartCapture(&g_Pa, 1, &sessionId); /* fails: no engine */
    PaSetEngineLoaded(&g_Pa, TRUE);
    (VOID)PaStartCapture(&g_Pa, 1, &sessionId);
    (VOID)PaSetFilter(&g_Pa, sessionId, 0x06 /* TCP */, 80, 443, FALSE);
    (VOID)PaQueryStats(&g_Pa, sessionId, &packets);
    (VOID)PaStopCapture(&g_Pa, sessionId);

    /* The twelve exported signatures and the pktmon call interface are GAPs: the API's exports are documented only by their consumers, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PaPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PaPassThrough;
    return STATUS_SUCCESS;
}
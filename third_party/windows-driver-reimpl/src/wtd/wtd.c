/*
 * wtd.c — Clean-room C reimplementation of Microsoft's wtd.sys
 *            ("WTD Driver", 139 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "WTD Driver" - an abbreviation the string table never expands - with three DLLs: ntoskrnl,
 *    fwpkclnt and WDFLDR.
 * 2. The strings do the explaining: NsrSubLayer, "nsr sublayer", NsAleFlowEstablishedV4 and V6, NsStreamV4 and V6, and
 *    finally "Filter used to capture Stream traffic". That is a set of WFP callouts: ALE flow-established at both IP
 *    versions and stream callouts at both, whose stated purpose is CAPTURING stream traffic.
 * 3. ALE_FLOW_ESTABLISHED is the layer that fires once per connection rather than once per packet, which is precisely what
 *    makes it the right place to learn which process connected where using what protocol. WdNisDrv (round 285) needs the
 *    same information, so these two look like sibling components of one system: that one DETECTS - handing suspicious flows
 *    to an engine - while this one RECORDS. Detection judges, recording preserves evidence.
 * 4. The ACL is the narrowest in this project: D:P(A;;GA;;;S-1-5-80-2776957860-...). S-1-5-80 is a SERVICE sid, spelled out
 *    in full rather than the predefined aliases LS and RC used elsewhere, and SYSTEM is not in the list at all. Even rassstp,
 *    which allowed only Local Service and System, was wider. Flow records are that sensitive: they see every connection, so
 *    exactly one service may touch them.
 * 5. The device name is a raw guid, \Device\F70CD4CC-76B0-48DE-817F-4E22CCABCC17, and both it and its DOS alias are guid
 *    based while WdNisDrv's is readable. That is deliberate - a component that should not be found by name is not given a
 *    name to find.
 * 6. The design lesson is why recording deserves its own driver at all. Detection and recording have OPPOSITE constraints:
 *    detection must be fast and only touches what looks suspicious, while recording must be complete and can be buffered
 *    for later analysis; when detection fails you miss a threat, when recording fails you lose evidence. Different
 *    requirements pulling in opposite directions is exactly when to split an implementation.
 * 7. Honesty about the unknown: WTD is never expanded in the strings, and it is NOT guessed at as "Windows Threat
 *    Detection" or "Windows Telemetry Driver". What the evidence supports is recorded - WFP stream recording, a
 *    single-service ACL, a guid device name - and the expansion stays a gap.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - What WTD stands for.
 *  - The record format.
 *  - The interface to its consumer.
 *  - Sublayer priority.
 *  - Where records are written.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define WT_POOL_TAG 0x64747777u   /* 'wwtd' */
#define WT_MAX_RECORDS 16

/* Observed strings. */
static const WCHAR g_DeviceGuidName[] = L"\\Device\\F70CD4CC-76B0-48DE-817F-4E22CCABCC17";
static const WCHAR g_SublayerName[] = L"NsrSubLayer";
static const WCHAR g_SublayerDescription[] = L"nsr sublayer";
static const WCHAR g_AleV4[] = L"NsAleFlowEstablishedV4";
static const WCHAR g_AleV6[] = L"NsAleFlowEstablishedV6";
static const WCHAR g_StreamV4[] = L"NsStreamV4";
static const WCHAR g_StreamV6[] = L"NsStreamV6";
static const WCHAR g_FilterPurpose[] = L"Filter used to capture Stream traffic";
/* A single service sid, spelled out: not SYSTEM, not Administrators, not an alias. */
static const WCHAR g_Sddl[] =
    L"D:P(A;;GA;;;S-1-5-80-2776957860-1097445026-538298369-1343338959-476919943)";

/* Which callout produced a record. */
typedef enum _WT_ORIGIN {
    WtOriginAleV4 = 0,
    WtOriginAleV6,
    WtOriginStreamV4,
    WtOriginStreamV6
} WT_ORIGIN;

/* One recorded flow: evidence, not a verdict. */
typedef struct _WT_RECORD {
    ULONG       RecordId;
    WT_ORIGIN   Origin;
    ULONG       ProcessId;
    ULONG       LocalPort;
    ULONG       RemotePort;
    ULONG       RemoteAddressV4;
    ULONG64     BytesIn;
    ULONG64     BytesOut;
    BOOLEAN     Established;
    BOOLEAN     Complete;
} WT_RECORD, *PWT_RECORD;

typedef struct _WT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WT_RECORD       Records[WT_MAX_RECORDS];
    ULONG           RecordCount;
    ULONG           Connections;
    ULONG           StreamsSeen;
    ULONG           AccessDenials;
    BOOLEAN         SublayerAdded;
    EX_RUNDOWN_REF  Rundown;
} WT_STATE, *PWT_STATE;

static WT_STATE g_Wt;

/* ------------------------------------------------------------------ */
/* Access                                                            */
/* ------------------------------------------------------------------ */

/*
 * Only the one service may open this device. There is no SYSTEM entry and no administrator entry - the narrowest grant
 * recorded in this project, because flow records expose every connection the machine makes.
 */
static NTSTATUS
WtCheckAccess(_Inout_ PWT_STATE State, _In_ BOOLEAN IsOwningService)
{
    if (!IsOwningService) {
        State->AccessDenials++;
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Callouts                                                          */
/* ------------------------------------------------------------------ */

/*
 * The ALE layer fires once per connection and gives the owning process, which is why it is where a connection is recorded;
 * the stream layers then account for the bytes. Recording and detection both need this - the difference is that detection
 * judges and this preserves.
 * GAP: the callout registration and the sublayer that orders them.
 */
static NTSTATUS
WtRegisterCallouts(_Inout_ PWT_STATE State)
{
    State->SublayerAdded = TRUE;
    (VOID)g_DeviceGuidName;
    (VOID)g_SublayerName;
    (VOID)g_SublayerDescription;
    (VOID)g_AleV4;
    (VOID)g_AleV6;
    (VOID)g_StreamV4;
    (VOID)g_StreamV6;
    (VOID)g_FilterPurpose;
    (VOID)g_Sddl;
    return STATUS_SUCCESS;
}

static NTSTATUS
WtRecordConnection(_Inout_ PWT_STATE State, _In_ WT_ORIGIN Origin, _In_ ULONG ProcessId,
                   _In_ ULONG LocalPort, _In_ ULONG RemotePort, _In_ ULONG RemoteAddressV4,
                   _Out_ PULONG RecordId)
{
    KIRQL irql;
    PWT_RECORD record;

    if (Origin != WtOriginAleV4 && Origin != WtOriginAleV6) {
        return STATUS_INVALID_PARAMETER;    /* connection records come from the ALE layer */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RecordCount >= WT_MAX_RECORDS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    record = &State->Records[State->RecordCount++];
    RtlZeroMemory(record, sizeof(*record));
    record->RecordId = State->RecordCount;
    record->Origin = Origin;
    record->ProcessId = ProcessId;
    record->LocalPort = LocalPort;
    record->RemotePort = RemotePort;
    record->RemoteAddressV4 = RemoteAddressV4;
    record->Established = TRUE;
    State->Connections++;
    KeReleaseSpinLock(&State->Lock, irql);

    *RecordId = record->RecordId;
    return STATUS_SUCCESS;
}

/*
 * Stream accounting is separate from connection records because it happens per packet: a record has to stay open and
 * accumulate, which is why Complete is a distinct state rather than the absence of one.
 */
static NTSTATUS
WtAccountStream(_Inout_ PWT_STATE State, _In_ ULONG RecordId, _In_ ULONG64 BytesIn,
                _In_ ULONG64 BytesOut)
{
    ULONG i;

    for (i = 0; i < State->RecordCount; i++) {
        PWT_RECORD record = &State->Records[i];

        if (record->RecordId != RecordId) {
            continue;
        }
        record->BytesIn += BytesIn;
        record->BytesOut += BytesOut;
        State->StreamsSeen++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
WtCloseRecord(_Inout_ PWT_STATE State, _In_ ULONG RecordId)
{
    ULONG i;

    for (i = 0; i < State->RecordCount; i++) {
        if (State->Records[i].RecordId == RecordId) {
            State->Records[i].Established = FALSE;
            State->Records[i].Complete = TRUE;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Query                                                            */
/* ------------------------------------------------------------------ */

/*
 * A record is read, never modified: the whole value of evidence is that nobody can adjust it after the fact.
 */
static NTSTATUS
WtReadRecord(_Inout_ PWT_STATE State, _In_ ULONG RecordId, _In_ BOOLEAN IsOwningService,
             _Out_ PWT_RECORD Out)
{
    ULONG i;

    if (WtCheckAccess(State, IsOwningService) != STATUS_SUCCESS) {
        return STATUS_ACCESS_DENIED;
    }
    for (i = 0; i < State->RecordCount; i++) {
        if (State->Records[i].RecordId == RecordId) {
            *Out = State->Records[i];
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG recordId = 0;
    WT_RECORD copy;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wt, sizeof(g_Wt));
    KeInitializeSpinLock(&g_Wt.Lock);
    ExInitializeRundownProtection(&g_Wt.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceGuidName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wt.Self = deviceObject;

    (VOID)WtRegisterCallouts(&g_Wt);

    /* One connection recorded at the ALE layer, two stream accountings, then the record closed and read back. */
    (VOID)WtRecordConnection(&g_Wt, WtOriginAleV4, 4242, 51515, 443, 0xC0A80102, &recordId);
    (VOID)WtAccountStream(&g_Wt, recordId, 1200, 400);
    (VOID)WtAccountStream(&g_Wt, recordId, 800, 100);
    WtCloseRecord(&g_Wt, recordId);
    (VOID)WtReadRecord(&g_Wt, recordId, TRUE, &copy);
    (VOID)WtReadRecord(&g_Wt, recordId, FALSE, &copy);    /* refused: not the owning service */

    /* The WFP callout registration is a GAP: fwpsk.h is not in this header set, so it is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WtPassThrough;
    return STATUS_SUCCESS;
}
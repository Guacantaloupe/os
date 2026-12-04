/*
 * bfs.c — Clean-room C reimplementation of Microsoft's bfs.sys
 *          ("Bfs Filter Driver", 191 KB, 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bfs Filter Driver"; four DLLs - ntoskrnl, FLTMGR, cng and msrpc, so a minifilter with cryptography and RPC. The
 *    decisive strings are \Registry\WC\Silo and appSiloFileSystem.
 * 2. Silo is Windows' isolation primitive: containers, AppContainers and the new Agentic AppContainer all run inside one. So BFS is the
 *    BROKERED file system for Silos - a process in a silo cannot simply open these paths, it must ask the broker, which decides and then
 *    acts on its behalf. Brokered access inserts a decision point between process and file, which is a different shape from luafv's
 *    redirection or wcifs's layer merging.
 * 3. Why a broker is needed: a silo sees nothing of the host by default, yet some access is legitimate - shared configuration under
 *    ProgramData, user-authorized folders for packaged apps, and the per-session paths implied by Sessions and LOCAL. So the rule is "may
 *    this process in this silo reach this path", answered from configuration under \Registry\WC\Silo.
 * 4. AgenticAppContainer is the newest thing in this file: a sandbox for AI agents, which need to run code and read files while staying
 *    isolated. The notable point is how ordinary the answer is - another Silo, another set of broker rules. A good isolation primitive
 *    absorbs new requirements without new architecture, and that is exactly what this shows.
 * 5. MaximumTunnelEntries is the subtlest finding. NTFS tunnels: delete a file and recreate it with the same name soon after, and the new
 *    file inherits the old timestamps, for compatibility with old programs that write a temporary file, delete it and rename. The tunnel
 *    table is what makes that work - and it is also a CROSS-SILO SIDE CHANNEL, because a process can infer what another silo had by deleting
 *    and recreating and watching the timestamps. So the table has to be per-silo or bounded, which is what these two values do. A feature
 *    that exists purely for compatibility turning into a security hole, the same shape as luafv's VirtualStore exposure.
 * 6. cng with SHA256 and HashDigestLength says the broker hashes files, most likely for integrity verification before or after granting
 *    access. Four drivers here now use hashing to make a decision: ucpd for names and signatures, AppvStrm for packages, nvdimm and pmem for
 *    namespace encryption, and this one for brokering.
 * 7. The isolation picture is now complete across five layers - silos at the file system level through this driver, App-V connection groups
 *    between packages, AppContainers for packaged apps, VTLs for the secure world, and nested virtualisation at the hypervisor. This is the
 *    only one enforcing isolation IN the file system; the rest are lower down.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The silo configuration format.
 *  - The brokering decision path.
 *  - How the tunnel table is isolated.
 *  - When hashing happens.
 *  - The RPC interface to the container service.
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

#define BF_POOL_TAG 0x73666273u   /* 'sbfs' */
#define BF_MAX_SILOS 4
#define BF_MAX_TUNNELS 8

/* Observed strings. */
static const WCHAR g_SiloRegistry[] = L"\\Registry\\WC\\Silo";
static const WCHAR g_SiloFileSystem[] = L"appSiloFileSystem";
static const WCHAR g_AgenticContainer[] = L"AgenticAppContainer";
static const WCHAR g_ProgramData[] = L"ProgramData";
static const WCHAR g_Sessions[] = L"Sessions\\";
static const WCHAR g_Local[] = L"\\LOCAL\\";
static const WCHAR g_MupDevice[] = L"\\Device\\Mup";
static const WCHAR g_BfsDevice[] = L"\\Device\\Bfs";
static const WCHAR g_BfsConfig[] = L"\\SystemRoot\\System32\\config\\BFS";
static const WCHAR g_ValueMaxTunnels[] = L"MaximumTunnelEntries";
static const WCHAR g_ValueTunnelAge[] = L"MaximumTunnelEntryAgeInSeconds";
static const WCHAR g_ValueHashLength[] = L"HashDigestLength";
static const WCHAR g_HashAlgorithm[] = L"SHA256";
static const WCHAR g_ValueTunnelCap[] = L"150000";

/* What kind of silo is asking. */
typedef enum _BF_SILO_KIND {
    BfSiloContainer = 0,
    BfSiloAppContainer,
    BfSiloAgentic                  /* an AI agent's sandbox: just another silo */
} BF_SILO_KIND;

/* Where a path lives relative to the silo. */
typedef enum _BF_ZONE {
    BfZonePrivate = 0,             /* inside the silo */
    BfZoneShared,                  /* ProgramData and other host-shared paths */
    BfZoneSession,                 /* per-session */
    BfZoneRemote                   /* reached over MUP */
} BF_ZONE;

/* A tunnel entry: a deleted file's timestamps, kept for same-name recreation. */
typedef struct _BF_TUNNEL {
    ULONG       EntryId;
    ULONG       SiloId;            /* the table must not leak across silos */
    ULONG64     LastWriteTime;
    BOOLEAN     InUse;
} BF_TUNNEL, *PBF_TUNNEL;

typedef struct _BF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ULONG           SiloCount;
    ULONG           MaxTunnelEntries;
    ULONG           TunnelAgeSeconds;
    BF_TUNNEL       Tunnels[BF_MAX_TUNNELS];
    ULONG           TunnelCount;
    ULONG           TunnelsExpired;
    ULONG           BrokeredAccesses;
    ULONG           Denials;
    ULONG           HashChecks;
    ULONG           AgenticSilos;
    BOOLEAN         FilterAttached;
    EX_RUNDOWN_REF  Rundown;
} BF_STATE, *PBF_STATE;

static BF_STATE g_Bf;

/* ------------------------------------------------------------------ */
/* Brokering                                                         */
/* ------------------------------------------------------------------ */

/*
 * The is the only decision this driver makes: may this silo reach this path. A silo sees nothing of the host by default, so ProgramData and
 * other shared locations are the exceptions, and they are granted from per-silo registry configuration rather than granted broadly.
 * GAP: the registry read and the actual open.
 */
static NTSTATUS
BfBrokerAccess(_Inout_ PBF_STATE State, _In_ ULONG SiloId, _In_ BF_ZONE Zone,
               _In_ BOOLEAN SiloMayReadShared, _Out_ PBOOLEAN Allow)
{
    *Allow = FALSE;
    State->BrokeredAccesses++;

    switch (Zone) {
    case BfZonePrivate:
        *Allow = TRUE;                  /* a silo's own files are its own */
        return STATUS_SUCCESS;
    case BfZoneShared:
        if (SiloMayReadShared) {
            *Allow = TRUE;
            (VOID)g_ProgramData;
            (VOID)g_SiloRegistry;
            return STATUS_SUCCESS;
        }
        break;
    case BfZoneSession:
        *Allow = TRUE;                  /* session-scoped, already isolated by the session */
        (VOID)g_Sessions;
        (VOID)g_Local;
        return STATUS_SUCCESS;
    case BfZoneRemote:
        /* Anything across MUP has to be brokered as well, because it leaves the machine. */
        (VOID)g_MupDevice;
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }

    State->Denials++;
    (VOID)SiloId;
    (VOID)g_BfsDevice;
    (VOID)g_SiloFileSystem;
    return STATUS_ACCESS_DENIED;
}

static NTSTATUS
BfRegisterSilo(_Inout_ PBF_STATE State, _In_ BF_SILO_KIND Kind, _Out_ PULONG SiloId)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SiloCount >= BF_MAX_SILOS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->SiloCount++;
    if (Kind == BfSiloAgentic) {
        State->AgenticSilos++;
        (VOID)g_AgenticContainer;
    }
    *SiloId = State->SiloCount;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Tunnels                                                           */
/* ------------------------------------------------------------------ */

/*
 * NTFS tunneling lets a recreated file inherit the timestamps of the deleted one, for the sake of old programs that write a temporary file,
 * delete it and rename. In a silo that becomes a side channel - delete, recreate, watch the timestamp, and learn what another silo had. So
 * the table is per-silo and bounded, which is what these two values exist for.
 */
static NTSTATUS
BfRecordTunnel(_Inout_ PBF_STATE State, _In_ ULONG SiloId, _In_ ULONG64 LastWriteTime)
{
    KIRQL irql;
    ULONG i;
    PBF_TUNNEL entry = NULL;

    KeAcquireSpinLock(&State->Lock, &irql);

    if (State->TunnelCount >= State->MaxTunnelEntries) {
        /* Age out the oldest rather than grow without bound. */
        for (i = 0; i < BF_MAX_TUNNELS; i++) {
            if (State->Tunnels[i].InUse) {
                State->Tunnels[i].InUse = FALSE;
                State->TunnelsExpired++;
                State->TunnelCount--;
                break;
            }
        }
    }
    for (i = 0; i < BF_MAX_TUNNELS; i++) {
        if (!State->Tunnels[i].InUse) {
            entry = &State->Tunnels[i];
            break;
        }
    }
    if (entry == NULL) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    entry->EntryId = i + 1;
    entry->SiloId = SiloId;             /* scoped: never visible to another silo */
    entry->LastWriteTime = LastWriteTime;
    entry->InUse = TRUE;
    State->TunnelCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueMaxTunnels;
    (VOID)g_ValueTunnelAge;
    (VOID)g_ValueTunnelCap;
    return STATUS_SUCCESS;
}

static NTSTATUS
BfLookupTunnel(_Inout_ PBF_STATE State, _In_ ULONG SiloId, _Out_ PULONG64 LastWriteTime)
{
    ULONG i;

    for (i = 0; i < BF_MAX_TUNNELS; i++) {
        if (!State->Tunnels[i].InUse) {
            continue;
        }
        if (State->Tunnels[i].SiloId != SiloId) {
            continue;                   /* another silo's history stays hidden */
        }
        *LastWriteTime = State->Tunnels[i].LastWriteTime;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Integrity                                                         */
/* ------------------------------------------------------------------ */

/*
 * The broker hashes files, which is the reason cng is imported. A digest check before granting access means the decision rests on what the
 * file is, not only on its path.
 */
static NTSTATUS
BfVerifyHash(_Inout_ PBF_STATE State, _In_ BOOLEAN DigestMatches)
{
    State->HashChecks++;
    (VOID)g_HashAlgorithm;
    (VOID)g_ValueHashLength;
    (VOID)g_BfsConfig;

    if (!DigestMatches) {
        State->Denials++;
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG siloId = 0;
    BOOLEAN allow = FALSE;
    ULONG64 tunnelTime = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bf, sizeof(g_Bf));
    KeInitializeSpinLock(&g_Bf.Lock);
    ExInitializeRundownProtection(&g_Bf.Rundown);
    g_Bf.MaxTunnelEntries = BF_MAX_TUNNELS;
    g_Bf.TunnelAgeSeconds = 15;
    g_Bf.FilterAttached = TRUE;         /* GAP: FltRegisterFilter */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bf.Self = deviceObject;

    /* An agentic silo reads its own files, is refused ProgramData, and its tunnel history is invisible to a second silo. */
    (VOID)BfRegisterSilo(&g_Bf, BfSiloAgentic, &siloId);
    (VOID)BfBrokerAccess(&g_Bf, siloId, BfZonePrivate, FALSE, &allow);
    (VOID)BfBrokerAccess(&g_Bf, siloId, BfZoneShared, FALSE, &allow);   /* denied */
    (VOID)BfRecordTunnel(&g_Bf, siloId, 0x01D0000000000000ULL);
    (VOID)BfLookupTunnel(&g_Bf, siloId + 1, &tunnelTime);              /* not found: other silo */
    (VOID)BfVerifyHash(&g_Bf, TRUE);

    /* The minifilter registration, the silo configuration read and the RPC interface to the container service are GAPs: fltmgr.h and the silo
     * headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BfPassThrough;
    return STATUS_SUCCESS;
}
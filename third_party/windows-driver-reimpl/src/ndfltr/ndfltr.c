/*
 * ndfltr.c — Clean-room C reimplementation of Microsoft's ndfltr.sys
 *              ("NetworkDirect Support Filter Driver", 144 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NetworkDirect Support Filter Driver"; three DLLs - ntoskrnl, HAL and WDFLDR.
 * 2. The strings are what place it: mlx4_bus parameters and SOFTWARE\Winof. mlx4_bus is Mellanox's bus driver for the
 *    ConnectX-3 generation, and Winof is Windows OpenFabrics - both already seen in winverbs (round 244), so this round
 *    supplies its sibling. Windows has two user-mode paths to RDMA: WinVerbs through mlx4_bus, and NetworkDirect through
 *    this filter, which bridges NDIS to the RDMA hardware.
 * 3. busy_wait_behavior is the most RDMA-specific parameter here. RDMA's whole point is microsecond latency, and an
 *    interrupt costs tens of microseconds, so high-performance code POLLS instead of waiting - burning a core completely to
 *    save a few microseconds. That is precisely why ExecutionContext (round 281) exists: a busy-wait needs a core of its
 *    own. The two drivers form a causal chain in this project - this one wants to busy-wait, that one supplies the
 *    dedicated CPU to busy-wait on.
 * 4. RandomQpnAllocation carries a security meaning. A queue pair number identifies an RDMA connection, and if QPNs were
 *    predictable an attacker could guess one and inject packets into somebody else's connection. Randomising them is
 *    hardening of the same kind as TCP's randomised initial sequence numbers - the first time this project has recorded
 *    identifier randomisation used purely for security.
 * 5. The SDDL brings RC back for the second time, after iaLPSSi_I2C (round 264), but here with GR only while that one gave
 *    GRGW. Restricted code may READ RDMA device information; the I2C case needed to write configuration to a sensor. The
 *    width of the grant keeps tracking what the consumer actually must do.
 * 6. The Winof path is a Linux inheritance trace: OpenFabrics is the cross-platform port of OFED, Linux's RDMA stack, and
 *    this driver still honours its configuration conventions even after NDK became the preferred interface. That makes three
 *    Linux-descended components here, with winverbs and usbip - unsurprising, since high-performance computing software is
 *    Linux-dominated and Windows had to interoperate with it.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full NDK interface.
 *  - The interface to mlx4_bus.
 *  - How QPN randomisation is done.
 *  - The busy-wait mechanism.
 *  - The complete Winof configuration semantics.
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

#define NF_POOL_TAG 0x746c6664u   /* 'dflt' */
#define NF_MAX_CONNECTIONS 8

/* Observed strings. */
static const WCHAR g_Mlx4Key[] =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\SERVICES\\mlx4_bus\\Parameters\\";
static const WCHAR g_WinofKey[] = L"\\REGISTRY\\MACHINE\\SOFTWARE\\Winof\\";
static const WCHAR g_ValueBusyWait[] = L"busy_wait_behavior";
static const WCHAR g_ValueRandomQpn[] = L"RandomQpnAllocation";
static const WCHAR g_ValueModeFlags[] = L"ModeFlags";
static const WCHAR g_ValueGuInit[] = L"GU_INIT";
static const WCHAR g_ValueMaxCmRetries[] = L"MaxCMRetries";
static const WCHAR g_ValueCmTimeout[] = L"RemoteCMResponseTimeout";
static const WCHAR g_Sddl[] =
    L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)";

/* How completion is detected, which is the central latency trade of RDMA. */
typedef enum _NF_COMPLETION {
    NfCompletionInterrupt = 0,      /* cheap in CPU, expensive in latency */
    NfCompletionBusyWait            /* burns a core, saves microseconds */
} NF_COMPLETION;

/* One NetworkDirect connection. */
typedef struct _NF_CONNECTION {
    ULONG           ConnectionId;
    ULONG           Qpn;            /* randomised on purpose: predictable is injectable */
    NF_COMPLETION   Completion;
    ULONG           CmRetries;
    ULONG           CmTimeouts;
    ULONG64         Sends;
    ULONG64         Receives;
    BOOLEAN         Connected;
} NF_CONNECTION, *PNF_CONNECTION;

typedef struct _NF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NF_CONNECTION   Connections[NF_MAX_CONNECTIONS];
    ULONG           ConnectionCount;
    ULONG           NextQpnSeed;
    NF_COMPLETION   DefaultCompletion;
    ULONG           MaxCmRetries;
    ULONG           CmTimeoutMs;
    BOOLEAN         RandomQpn;
    BOOLEAN         FilterAttached;
    EX_RUNDOWN_REF  Rundown;
} NF_STATE, *PNF_STATE;

static NF_STATE g_Nf;

/* ------------------------------------------------------------------ */
/* Queue pair numbers                                                */
/* ------------------------------------------------------------------ */

/*
 * A QPN identifies a connection at the hardware level. Sequential allocation would be predictable, and a predictable QPN
 * lets an attacker target someone else's connection - so it is randomised, the same hardening as TCP's random initial
 * sequence number.
 * GAP: the real generator, which must not be predictable given prior values.
 */
static ULONG
NfAllocateQpn(_Inout_ PNF_STATE State)
{
    if (!State->RandomQpn) {
        return ++State->NextQpnSeed;        /* sequential: simpler, and guessable */
    }
    /* A cheap mixing step stands in for the real generator. */
    State->NextQpnSeed = (State->NextQpnSeed * 1103515245u) + 12345u;
    return (State->NextQpnSeed >> 8) | 1u;  /* QPN zero is reserved */
}

/* ------------------------------------------------------------------ */
/* Connections                                                       */
/* ------------------------------------------------------------------ */

/*
 * Connection management has a retry budget and a timeout because the peer is another machine and the fabric is not
 * reliable at the connection level - a CM request that gets no answer must be retried, then given up on, rather than
 * hanging forever.
 * GAP: the CM exchange and the mlx4_bus interface.
 */
static NTSTATUS
NfConnect(_Inout_ PNF_STATE State, _In_ NF_COMPLETION Completion, _Out_ PULONG ConnectionId)
{
    KIRQL irql;
    PNF_CONNECTION connection;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ConnectionCount >= NF_MAX_CONNECTIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    connection = &State->Connections[State->ConnectionCount++];
    RtlZeroMemory(connection, sizeof(*connection));
    connection->ConnectionId = State->ConnectionCount;
    connection->Qpn = NfAllocateQpn(State);
    connection->Completion = Completion;
    connection->Connected = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *ConnectionId = connection->ConnectionId;
    (VOID)g_Mlx4Key;
    (VOID)g_WinofKey;
    return STATUS_SUCCESS;
}

/*
 * busy_wait_behavior is the parameter that makes this driver's raison d'etre visible: polling instead of waiting for an
 * interrupt is how RDMA reaches microsecond latencies, and it costs a whole core - which is exactly what ExecutionContext
 * hands out.
 */
static NTSTATUS
NfSetCompletion(_Inout_ PNF_STATE State, _In_ ULONG ConnectionId, _In_ NF_COMPLETION Completion)
{
    ULONG i;

    for (i = 0; i < State->ConnectionCount; i++) {
        if (State->Connections[i].ConnectionId != ConnectionId) {
            continue;
        }
        State->Connections[i].Completion = Completion;
        if (Completion == NfCompletionBusyWait) {
            (VOID)g_ValueBusyWait;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
NfSend(_Inout_ PNF_STATE State, _In_ ULONG ConnectionId, _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->ConnectionCount; i++) {
        PNF_CONNECTION connection = &State->Connections[i];

        if (connection->ConnectionId != ConnectionId || !connection->Connected) {
            continue;
        }
        if (Length == 0) {
            return STATUS_INVALID_PARAMETER;
        }
        /* GAP: posting to the mlx4_bus queue pair. */
        connection->Sends++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * A CM exchange that goes unanswered is retried up to the configured budget, then abandoned. Hanging is worse than failing,
 * because the application cannot tell a slow fabric from a dead one.
 */
static VOID
NfOnCmTimeout(_Inout_ PNF_STATE State, _In_ ULONG ConnectionId)
{
    ULONG i;

    for (i = 0; i < State->ConnectionCount; i++) {
        PNF_CONNECTION connection = &State->Connections[i];

        if (connection->ConnectionId != ConnectionId) {
            continue;
        }
        connection->CmTimeouts++;
        if (connection->CmRetries >= State->MaxCmRetries) {
            connection->Connected = FALSE;      /* give up rather than hang */
        } else {
            connection->CmRetries++;
            (VOID)g_ValueMaxCmRetries;
            (VOID)g_ValueCmTimeout;
            (VOID)State->CmTimeoutMs;
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

/*
 * The Winof key is a Linux inheritance trace: OpenFabrics is the cross-platform port of OFED, and this driver still honours
 * its configuration conventions even after NDK became the preferred interface on Windows.
 */
static VOID
NfLoadConfiguration(_Inout_ PNF_STATE State)
{
    State->DefaultCompletion = NfCompletionInterrupt;
    State->MaxCmRetries = 3;
    State->CmTimeoutMs = 1000;
    State->RandomQpn = TRUE;                /* random by default: security beats simplicity */
    State->FilterAttached = TRUE;

    (VOID)g_ValueRandomQpn;
    (VOID)g_ValueModeFlags;
    (VOID)g_ValueGuInit;
    (VOID)g_Sddl;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG connectionId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nf, sizeof(g_Nf));
    KeInitializeSpinLock(&g_Nf.Lock);
    ExInitializeRundownProtection(&g_Nf.Rundown);
    g_Nf.NextQpnSeed = 0x1234;
    NfLoadConfiguration(&g_Nf);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nf.Self = deviceObject;

    /* A connection that switches to busy-wait and sends, then a CM timeout that retries. */
    (VOID)NfConnect(&g_Nf, NfCompletionInterrupt, &connectionId);
    (VOID)NfSetCompletion(&g_Nf, connectionId, NfCompletionBusyWait);
    (VOID)NfSend(&g_Nf, connectionId, 4096);
    NfOnCmTimeout(&g_Nf, connectionId);

    /* The KMDF registration, the NDIS filter attachment and the mlx4_bus interface are GAPs: wdf.h, ndis.h and the
     * NetworkDirect headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NfPassThrough;
    return STATUS_SUCCESS;
}
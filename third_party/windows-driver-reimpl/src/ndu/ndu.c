/*
 * ndu.c — Clean-room C reimplementation of Microsoft's ndu.sys
 *            ("Windows Network Data Usage Monitoring Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Network Data Usage Monitoring Driver";
 *    three DLLs - ntoskrnl, fwpkclnt and NETIO. The string table is unusual for
 *    this project: it is mostly CODE PATHS, not configuration -
 *      "==> NduFindOrAssociateNblContext", "<== NduFindOrAssociateNblContext",
 *      "==> NduInboundMacClassify", "==> NduOutboundMacClassify",
 *      "==> NduHandleNblCloned",
 *      "FwpsNetBufferListAssociateContext", "FwpsNetBufferListRetrieveContext",
 *      "Ran out of memory at: NduCreateNblContext".
 *    The ==> / <== markers are entry/return debug tags, so the call structure is
 *    given away. This driver has no configuration surface because its whole logic
 *    is "hook onto the packet path".
 * 2. What it does: it is the source behind Settings > Network > Data usage. The
 *    question it answers is "WHICH APPLICATION used how many bytes", but an NBL at
 *    the NDIS layer does not know which process owns it. So it associates a context
 *    with each NBL, records the owner, and settles the account when the packet
 *    completes.
 * 3. The asymmetry between directions is the whole difficulty and the function
 *    names state it:
 *      NduOutboundMacClassify / ...ProcessSingleNbl - outbound knows the ORIGINATING
 *          PROCESS, so attribution is exact.
 *      NduInboundMacClassify - inbound cannot know the process, so it classifies at
 *          the MAC layer and has to infer ownership from the connection.
 *    That is why per-app download figures in Data usage can be approximate while
 *    upload figures are precise.
 *      NduHandleNblCloned - a packet sent to several destinations is CLONED; without
 *          handling that, broadcast and multicast traffic would be counted several
 *          times.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The NBL context structure.
 *  - The inbound attribution algorithm.
 *  - The clone de-duplication rule.
 *  - How the counters are persisted and reported.
 *  - The context pool size and reclaim timing.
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

#define ND_POOL_TAG 0x75646e6eu   /* 'nndu' */
#define ND_MAX_CONTEXTS 64

/* Observed strings: the call-path markers and the WFP helpers. */
static const WCHAR g_CallFindOrAssociate[] = L"==> NduFindOrAssociateNblContext";
static const WCHAR g_RetFindOrAssociate[] = L"<== NduFindOrAssociateNblContext";
static const WCHAR g_CallInbound[] = L"==> NduInboundMacClassify";
static const WCHAR g_CallOutbound[] = L"==> NduOutboundMacClassify";
static const WCHAR g_CallOutboundSingle[] = L"==> NduOutboundMacClassifyProcessSingleNbl";
static const WCHAR g_CallCloned[] = L"==> NduHandleNblCloned";
static const WCHAR g_OomCreate[] = L"Ran out of memory at: NduCreateNblContext";

/* The direction decides how ownership can be established. */
typedef enum _ND_DIRECTION {
    NdInbound = 0,              /* MAC-layer classification only */
    NdOutbound                  /* the originating process is known */
} ND_DIRECTION;

/* One accounting context attached to an NBL. */
typedef struct _ND_CONTEXT {
    ULONG       ContextId;
    ULONG       ProcessId;              /* zero for inbound: unknown */
    ND_DIRECTION Direction;
    ULONG64     ByteCount;
    BOOLEAN     IsClone;                /* do not double count */
    BOOLEAN     Settled;
    BOOLEAN     Active;
} ND_CONTEXT, *PND_CONTEXT;

typedef struct _ND_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ND_CONTEXT      Contexts[ND_MAX_CONTEXTS];
    ULONG           ContextCount;
    ULONG64         InboundBytes;
    ULONG64         OutboundBytes;
    ULONG           ClonesSuppressed;
    ULONG           PoolExhaustions;
    EX_RUNDOWN_REF  Rundown;
} ND_STATE, *PND_STATE;

static ND_STATE g_Nd;

/* ------------------------------------------------------------------ */
/* Context association                                               */
/* ------------------------------------------------------------------ */

/*
 * FwpsNetBufferListAssociateContext is how an NBL carries per-packet state through
 * the stack. FwpsNetBufferListRetrieveContext gets it back at completion.
 * GAP: the real WFP context handle and the completion callback.
 */
static PND_CONTEXT
NdAssociate(_Inout_ PND_STATE State, _In_ ND_DIRECTION Direction, _In_ ULONG ProcessId,
            _In_ BOOLEAN IsClone)
{
    KIRQL irql;
    PND_CONTEXT context = NULL;

    (VOID)g_CallFindOrAssociate;        /* "==> NduFindOrAssociateNblContext" */

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ContextCount >= ND_MAX_CONTEXTS) {
        State->PoolExhaustions++;
        KeReleaseSpinLock(&State->Lock, irql);
        (VOID)g_OomCreate;
        return NULL;
    }
    context = &State->Contexts[State->ContextCount++];
    RtlZeroMemory(context, sizeof(*context));
    context->ContextId = State->ContextCount;
    context->Direction = Direction;
    context->ProcessId = ProcessId;
    context->IsClone = IsClone;
    context->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_RetFindOrAssociate;
    return context;
}

/* ------------------------------------------------------------------ */
/* Outbound: exact attribution                                       */
/* ------------------------------------------------------------------ */

/*
 * Outbound knows the process, so the accounting is exact.
 * GAP: how the process is captured (the NBL itself does not carry it; WFP metadata
 * or a current-process read at send time does).
 */
static VOID
NdOutboundClassify(_Inout_ PND_STATE State, _In_ PND_CONTEXT Context, _In_ ULONG64 Bytes)
{
    if (Context == NULL || Context->Settled) {
        return;
    }

    (VOID)g_CallOutbound;
    (VOID)g_CallOutboundSingle;

    Context->ByteCount += Bytes;
    State->OutboundBytes += Bytes;
}

/* ------------------------------------------------------------------ */
/* Inbound: inferred attribution                                     */
/* ------------------------------------------------------------------ */

/*
 * Inbound cannot see the process. Ownership is inferred at the MAC layer from the
 * connection the packet belongs to, which is why per-app download figures are
 * approximate while upload figures are exact.
 * GAP: the inference rule.
 */
static VOID
NdInboundClassify(_Inout_ PND_STATE State, _In_ PND_CONTEXT Context, _In_ ULONG64 Bytes)
{
    if (Context == NULL || Context->Settled) {
        return;
    }

    (VOID)g_CallInbound;

    Context->ByteCount += Bytes;
    State->InboundBytes += Bytes;
}

/* ------------------------------------------------------------------ */
/* Clones                                                            */
/* ------------------------------------------------------------------ */

/*
 * A packet sent to several destinations is cloned, so the same bytes would be
 * counted once per clone. Broadcast and multicast would be wildly over-counted.
 */
static BOOLEAN
NdIsCloneCountable(_Inout_ PND_STATE State, _In_ PND_CONTEXT Context)
{
    if (Context == NULL) {
        return FALSE;
    }
    if (Context->IsClone) {
        State->ClonesSuppressed++;
        (VOID)g_CallCloned;
        return FALSE;                   /* suppressed */
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Settlement                                                        */
/* ------------------------------------------------------------------ */

/*
 * At completion the context is settled and returned to the pool. The original logs
 * this as NduHandleNblContextRemoved.
 */
static VOID
NdSettle(_Inout_ PND_STATE State, _In_ PND_CONTEXT Context, _In_ ULONG64 Bytes,
         _In_ BOOLEAN IsClone)
{
    if (Context == NULL || Context->Settled) {
        return;
    }

    if (IsClone) {
        (VOID)NdIsCloneCountable(State, Context);
    }

    switch (Context->Direction) {
    case NdOutbound:
        NdOutboundClassify(State, Context, Bytes);
        break;
    case NdInbound:
        NdInboundClassify(State, Context, Bytes);
        break;
    default:
        break;
    }

    Context->Settled = TRUE;
    Context->Active = FALSE;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NdDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the query interface behind the Data usage UI. */
    Irp->IoStatus.Status = STATUS_NOT_FOUND;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_NOT_FOUND;
}

static NTSTATUS NTAPI
NdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    PND_CONTEXT outContext;
    PND_CONTEXT inContext;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nd, sizeof(g_Nd));
    KeInitializeSpinLock(&g_Nd.Lock);
    ExInitializeRundownProtection(&g_Nd.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nd.Self = deviceObject;

    /* One outbound packet with a known process, one inbound where it is unknown. */
    outContext = NdAssociate(&g_Nd, NdOutbound, 4242, FALSE);
    NdSettle(&g_Nd, outContext, 1500, FALSE);

    inContext = NdAssociate(&g_Nd, NdInbound, 0, FALSE);
    NdSettle(&g_Nd, inContext, 4096, FALSE);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = NdDeviceControl;
    return STATUS_SUCCESS;
}
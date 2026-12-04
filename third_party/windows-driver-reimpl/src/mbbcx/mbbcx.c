/*
 * mbbcx.c — Clean-room C reimplementation of Microsoft's MbbCx.sys
 *             ("Windows Mobile Broadband Class Extension", 480 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Mobile Broadband Class Extension"; five DLLs - ntoskrnl, WDFLDR, NDIS, NETIO and WppRecorder. NetAdapterCx appears in the STRING TABLE rather
 *    than the import list, along with an MBIM error helper and a C++ MbxDevice method.
 * 2. That is the structural surprise: this class extension is built on another class extension. The stack runs vendor MBB driver, then MbbCx, then NetAdapterCx, then NDIS -
 *    four framework layers, the deepest in this project, and the only nested class extension here.
 * 3. Nesting works because a class extension is just a set of callbacks and state added to a device object: NetAdapterCx adds "this is a network adapter" and MbbCx adds "and it
 *    is mobile broadband". Orthogonal composition rather than a class extension per combination, which is what keeps the combinatorial explosion away. Three models of multi-driver
 *    cooperation now appear here - stacking, StorPort's single framework, and FltMgr's altitude ordering - and stacking is the most flexible.
 * 4. MbbUtilSendMbimError names MBIM, the Mobile Broadband Interface Model, which replaced vendor AT command sets because LTE modems need far more structured control than text
 *    commands can carry: registration, APNs, signal strength, SMS, SIM access. Binary messages instead of text.
 * 5. Two modems paths coexist: modem.sys still speaks AT commands for dial-up, and this speaks MBIM for 4G and 5G. Old dial-up hardware is still in service.
 * 6. NumberOfNetworkInterfaces and SecondaryInterfaceGuidInvalid show one device exposing several interfaces - a primary one for data and secondary ones for management, SMS and
 *    SIM - so commands must be routed to the right one, and some are invalid on the physical interface.
 * 7. MbbCxOnLimitMaxSupportedContexts bounds PDP contexts, because a modem supports only a handful of concurrent data connections. A hardware-imposed ceiling on a software
 *    resource - and the reason matters at the carrier level, since IMS for voice over LTE needs a context of its own alongside the internet one.
 * 8. The double colon in MbxDevice::PostPrepareHardware is the second appearance of C++ here. The Mbx prefix suggests a mailbox, which is the usual name for the control channel
 *    between host and baseband, and the timing is two-phase: the mailbox can only be created after the hardware is prepared, because only then are the baseband's capabilities
 *    known.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The MBIM message format.
 *  - Context management.
 *  - The baseband mailbox protocol.
 *  - Interface GUID assignment.
 *  - The WWAN service interface.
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

#define MB_POOL_TAG 0x7863626du   /* 'mbcx' */
#define MB_MAX_INTERFACES 4
#define MB_MAX_CONTEXTS 8

/* Observed strings. */
static const WCHAR g_NetAdapterCx[] = L"NetAdapterCx";       /* in the string table, not the imports */
static const WCHAR g_RemoveSession[] = L"RemoveSessionFromAdapterList";
static const WCHAR g_ValueInterfaceCount[] = L"NumberOfNetworkInterfaces";
static const WCHAR g_AdapterInit[] = L"MbbAdapterInitialize";
static const WCHAR g_EvtPostPrepare[] = L"EvtCxPostPrepareHardware";
static const WCHAR g_MbxPostPrepare[] = L"MbxDevice::PostPrepareHardware";
static const WCHAR g_ErrNonPhysical[] = L"MbbCxCommandOnNonPhysicalInterface";
static const WCHAR g_SendMbimError[] = L"MbbUtilSendMbimError";
static const WCHAR g_LimitContexts[] = L"MbbCxOnLimitMaxSupportedContexts";
static const WCHAR g_CreateAdapter[] = L"MbbCxMbxDeviceCreateAdapter";
static const WCHAR g_Completed[] = L"MbbCxCompleted";
static const WCHAR g_ErrSecondaryGuid[] = L"SecondaryInterfaceGuidInvalid";

/* A device exposes several interfaces; commands are only valid on some of them. */
typedef enum _MB_INTERFACE {
    MbInterfacePhysical = 0,        /* data path */
    MbInterfaceSecondary,           /* management, SMS, SIM */
    MbInterfaceNonPhysical          /* some commands are meaningless on the physical one */
} MB_INTERFACE;

/* One PDP context: a data connection, and the modem supports only a few. */
typedef struct _MB_CONTEXT {
    ULONG       ContextId;
    ULONG       Apn;
    ULONG       InterfaceId;
    ULONG64     BytesUp;
    ULONG64     BytesDown;
    BOOLEAN     Active;
    BOOLEAN     IsIms;              /* voice over LTE needs its own context */
} MB_CONTEXT, *PMB_CONTEXT;

typedef struct _MB_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MB_CONTEXT      Contexts[MB_MAX_CONTEXTS];
    ULONG           ContextCount;
    ULONG           MaxContexts;
    ULONG           InterfaceCount;
    ULONG           MbimMessages;
    ULONG           MbimErrors;
    ULONG           ContextRefusals;
    ULONG           InvalidInterfaceCommands;
    ULONG           Sessions;
    BOOLEAN         MailboxReady;   /* only after the hardware is prepared */
    EX_RUNDOWN_REF  Rundown;
} MB_STATE, *PMB_STATE;

static MB_STATE g_Mb;

/* ------------------------------------------------------------------ */
/* Mailbox and interfaces                                            */
/* ------------------------------------------------------------------ */

/*
 * The mailbox can only exist once the hardware is prepared, because only then are the baseband's capabilities known - a two-phase initialisation, and the reason the prepare
 * callback comes before the adapter can be created.
 * GAP: the MBIM message layout and the baseband mailbox protocol.
 */
static NTSTATUS
MbPrepareHardware(_Inout_ PMB_STATE State, _In_ ULONG InterfaceCount)
{
    if (InterfaceCount == 0 || InterfaceCount > MB_MAX_INTERFACES) {
        return STATUS_INVALID_PARAMETER;
    }
    /* Phase one: hardware is ready, so the mailbox can be opened. */
    State->MailboxReady = TRUE;
    State->InterfaceCount = InterfaceCount;
    /* Phase two: now an adapter can be created on it. */
    (VOID)g_EvtPostPrepare;
    (VOID)g_MbxPostPrepare;
    (VOID)g_ValueInterfaceCount;
    (VOID)g_NetAdapterCx;
    return STATUS_SUCCESS;
}

static NTSTATUS
MbCreateAdapter(_Inout_ PMB_STATE State)
{
    if (!State->MailboxReady) {
        /* No mailbox, no adapter: the ordering is not optional. */
        return STATUS_UNSUCCESSFUL;
    }
    (VOID)g_AdapterInit;
    (VOID)g_CreateAdapter;
    return STATUS_SUCCESS;
}

/*
 * Commands belong to particular interfaces: the physical one carries data, the secondary ones carry management, and some commands are invalid on the physical interface
 * altogether. Getting the routing wrong is what SecondaryInterfaceGuidInvalid reports.
 */
static NTSTATUS
MbSendCommand(_Inout_ PMB_STATE State, _In_ MB_INTERFACE Interface, _In_ ULONG Opcode)
{
    if (!State->MailboxReady) {
        return STATUS_UNSUCCESSFUL;
    }
    if (Interface == MbInterfaceNonPhysical) {
        /* Correctly addressed to a non-physical interface. */
        State->InvalidInterfaceCommands++;
        (VOID)g_ErrNonPhysical;
    }
    if (Interface == MbInterfaceSecondary && State->InterfaceCount < 2) {
        /* No secondary interface exists to take this command. */
        (VOID)g_ErrSecondaryGuid;
        return STATUS_INVALID_PARAMETER;
    }
    State->MbimMessages++;
    (VOID)g_SendMbimError;
    (VOID)g_Completed;
    (VOID)Opcode;
    return STATUS_SUCCESS;
}

static NTSTATUS
MbSendMbimError(_Inout_ PMB_STATE State, _In_ ULONG ErrorCode)
{
    if (ErrorCode == 0) {
        return STATUS_INVALID_PARAMETER;    /* zero means success, not an error */
    }
    State->MbimErrors++;
    (VOID)ErrorCode;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Contexts                                                          */
/* ------------------------------------------------------------------ */

/*
 * A context is a data connection, and the modem supports only a handful - a hardware ceiling. At the carrier level the count matters because IMS for voice over LTE needs its
 * own context beside the internet one, so a modem limited to two cannot do both comfortably.
 */
static NTSTATUS
MbActivateContext(_Inout_ PMB_STATE State, _In_ ULONG InterfaceId, _In_ ULONG Apn,
                  _In_ BOOLEAN IsIms, _Out_ PULONG ContextId)
{
    KIRQL irql;
    PMB_CONTEXT context;

    if (InterfaceId == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ContextCount >= State->MaxContexts) {
        /* At the hardware limit: refuse rather than degrade silently. */
        State->ContextRefusals++;
        KeReleaseSpinLock(&State->Lock, irql);
        (VOID)g_LimitContexts;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    context = &State->Contexts[State->ContextCount++];
    RtlZeroMemory(context, sizeof(*context));
    context->ContextId = State->ContextCount;
    context->InterfaceId = InterfaceId;
    context->Apn = Apn;
    context->IsIms = IsIms;
    context->Active = TRUE;
    State->Sessions++;
    *ContextId = context->ContextId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static VOID
MbDeactivateContext(_Inout_ PMB_STATE State, _In_ ULONG ContextId)
{
    ULONG i;

    for (i = 0; i < State->ContextCount; i++) {
        if (State->Contexts[i].ContextId != ContextId) {
            continue;
        }
        State->Contexts[i].Active = FALSE;
        State->Sessions--;
        (VOID)g_RemoveSession;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
MbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG contextId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mb, sizeof(g_Mb));
    KeInitializeSpinLock(&g_Mb.Lock);
    ExInitializeRundownProtection(&g_Mb.Rundown);
    g_Mb.MaxContexts = 2;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mb.Self = deviceObject;

    /* Hardware prepared with two interfaces, an adapter created, an internet context and an IMS context (hitting the limit of two), then a command on the secondary interface. */
    (VOID)MbPrepareHardware(&g_Mb, 2);
    (VOID)MbCreateAdapter(&g_Mb);
    (VOID)MbActivateContext(&g_Mb, 1, 0x01, FALSE, &contextId);
    (VOID)MbActivateContext(&g_Mb, 2, 0x02, TRUE, &contextId);
    (VOID)MbSendCommand(&g_Mb, MbInterfaceSecondary, 0x10);
    (VOID)MbSendMbimError(&g_Mb, 3);
    MbDeactivateContext(&g_Mb, 1);

    /* The MBIM message format, the mailbox protocol and the WWAN service interface are GAPs: the MBB headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MbPassThrough;
    return STATUS_SUCCESS;
}
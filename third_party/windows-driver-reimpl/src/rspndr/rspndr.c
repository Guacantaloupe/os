/*
 * rspndr.c — Clean-room C reimplementation of Microsoft's rspndr.sys
 *             ("Link-Layer Topology Responder Driver for NDIS 6")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Link-Layer Topology Responder Driver for NDIS 6";
 *    service group NDIS. Four DLLs: ntoskrnl, HAL, NDIS, NETIO.
 * 2. What it is: LLTD (Link-Layer Topology Discovery) is the protocol behind the
 *    Windows network map, and it ships as a PAIR - lltdio.sys initiates, this one
 *    responds. The name says it: Responder.
 * 3. Mechanism:
 *      ExNotifyCallback plus the string \Callback\LLTDCallback
 *          - the initiator and the responder do not call each other directly.
 *            They meet at a callback object. That decoupling is the design.
 *      PsCreateSystemThread + KeWaitForMultipleObjects + KeSetPriorityThread
 *          - one resident thread handles the answers.
 *      the timer and DPC set, plus an NPaged lookaside list for response buffers.
 *      registry: Services\Tcpip\Parameters\HostName (the host name goes into the
 *          response) and Services\Qwave\Parameters (Qwave is where the bandwidth
 *          information comes from).
 *      ZwCreateFile / ZwReadFile / ZwQueryInformationFile - the driver reads a
 *          file at startup; which one is a gap.
 *      InitSafeBootMode - behaviour differs in safe mode.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The LLTD TLV message format.
 *  - The \Callback\LLTDCallback interface signature.
 *  - What file the driver reads.
 *  - How Qwave bandwidth is obtained.
 *  - The SupportInfo structure.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define RS_POOL_TAG 0x6e707352u   /* 'Rspn' */

/* Observed strings. */
static const WCHAR g_CallbackName[] = L"\\Callback\\LLTDCallback";
static const WCHAR g_TcpipKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Tcpip\\Parameters";
static const WCHAR g_QwaveKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Qwave\\Parameters";
static const WCHAR g_ValueHostName[] = L"HostName";
static const WCHAR g_ValueSupportInfo[] = L"SupportInfo";
static const WCHAR g_MapperName[] = L"Mapper";

/* The callback object the two LLTD drivers meet at. */
typedef struct _RS_STATE {
    PDEVICE_OBJECT  Self;
    PVOID           CallbackObject;     /* \Callback\LLTDCallback */
    PVOID           ThreadHandle;       /* PsCreateSystemThread */
    KEVENT          StopEvent;
    KTIMER          Timer;
    KDPC            TimerDpc;
    KSPIN_LOCK      Lock;
    NPAGED_LOOKASIDE_LIST ResponseLookaside;
    UNICODE_STRING  HostName;
    ULONG           SupportInfo;
    BOOLEAN         SafeBoot;
    BOOLEAN         Running;
} RS_STATE, *PRS_STATE;

static RS_STATE g_Rs;

/* ------------------------------------------------------------------ */
/* Host name                                                         */
/* ------------------------------------------------------------------ */

/*
 * The LLTD response carries the machine's host name, which comes from the Tcpip
 * parameters key rather than from a kernel API.
 * GAP: the response TLV that carries it.
 */
static VOID
RsLoadHostName(_Inout_ PRS_STATE State)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    HANDLE key = NULL;

    UNREFERENCED_PARAMETER(State);
    RtlInitUnicodeString(&keyName, (PWSTR)g_TcpipKey);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    if (NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attributes))) {
        /* GAP: ZwQueryValueKey(g_ValueHostName) into State->HostName. */
        ZwClose(key);
    }

    (VOID)g_ValueHostName;
    (VOID)g_ValueSupportInfo;
    (VOID)g_QwaveKey;
}

/* ------------------------------------------------------------------ */
/* Callback object                                                   */
/* ------------------------------------------------------------------ */

/*
 * The initiator does not call into this driver directly: both meet at the
 * \Callback\LLTDCallback object, and ExNotifyCallback carries the request.
 * GAP: the callback signature and the request payload.
 */
static VOID
RsCallbackRoutine(_In_opt_ PVOID Context, _In_opt_ PVOID Argument1, _In_opt_ PVOID Argument2)
{
    PRS_STATE state = (PRS_STATE)Context;

    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);

    if (state == NULL) {
        return;
    }
    /* GAP: build and send the topology response. */
}

static NTSTATUS
RsRegisterCallback(_Inout_ PRS_STATE State)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    NTSTATUS status;

    RtlInitUnicodeString(&name, (PWSTR)g_CallbackName);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, NULL, NULL);

    status = ExCreateCallback((PCALLBACK_OBJECT *)&State->CallbackObject, &attributes, TRUE, TRUE);
    if (!NT_SUCCESS(status)) {
        State->CallbackObject = NULL;
        return status;
    }
    (VOID)ExRegisterCallback(State->CallbackObject, RsCallbackRoutine, State);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Response thread                                                   */
/* ------------------------------------------------------------------ */

/*
 * One resident thread waits for either the stop event or the timer; the driver
 * does not answer from DPC context because building a frame may block.
 * GAP: the actual request/response loop.
 */
static VOID
RsResponseThread(_In_ PVOID Context)
{
    PRS_STATE state = (PRS_STATE)Context;
    PVOID waitObjects[2];

    waitObjects[0] = &state->StopEvent;
    waitObjects[1] = &state->Timer;

    while (state->Running) {
        PVOID waitArray[2];

        waitArray[0] = waitObjects[0];
        waitArray[1] = waitObjects[1];
        (VOID)KeWaitForMultipleObjects(2, waitArray, WaitAny, Executive, KernelMode,
                                       FALSE, NULL, NULL);
        if (!state->Running) {
            break;
        }
        /* GAP: handle the queued topology request. */
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID
RsTimerDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
RsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING threadName;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rs, sizeof(g_Rs));
    KeInitializeSpinLock(&g_Rs.Lock);
    KeInitializeEvent(&g_Rs.StopEvent, NotificationEvent, FALSE);
    KeInitializeTimer(&g_Rs.Timer);
    KeInitializeDpc(&g_Rs.TimerDpc, RsTimerDpc, &g_Rs);
    ExInitializeNPagedLookasideList(&g_Rs.ResponseLookaside, NULL, NULL, 0,
                                    sizeof(ULONG) * 64, RS_POOL_TAG, 0);

    /* GAP: InitSafeBootMode is imported but not declared here. */
    g_Rs.SafeBoot = FALSE;

    status = IoCreateDevice(DriverObject, sizeof(RS_STATE), NULL,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rs.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Rs;

    RtlInitUnicodeString((PUNICODE_STRING)&g_Rs.HostName, L"");
    RsLoadHostName(&g_Rs);
    (VOID)RsRegisterCallback(&g_Rs);

    RtlInitUnicodeString(&threadName, L"LLTD Responder");
    g_Rs.Running = TRUE;
    status = PsCreateSystemThread(&g_Rs.ThreadHandle, 0, NULL, NULL, NULL,
                                  (PVOID)RsResponseThread, &g_Rs);
    if (!NT_SUCCESS(status)) {
        g_Rs.Running = FALSE;
    }

    (VOID)g_MapperName;
    (VOID)&RsTimerDpc;
    (VOID)ExNotifyCallback;
    (VOID)ExFreeToNPagedLookasideList;
    (VOID)ExAllocateFromNPagedLookasideList;
    (VOID)MmMapLockedPagesSpecifyCache;
    (VOID)ZwCreateFile;
    (VOID)ZwReadFile;
    /* NDIS registration is a GAP: ndis.h is absent from this header set, so
     * NdisRegisterProtocolDriver is recorded rather than called with an
     * invented characteristics block. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RsPassThrough;
    return STATUS_SUCCESS;
}
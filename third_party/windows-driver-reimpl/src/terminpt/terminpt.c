/*
 * terminpt.c — Clean-room C reimplementation of Microsoft's terminpt.sys
 *               ("Terminal Server Input Driver" 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Terminal Server Input Driver"; three DLLs - ntoskrnl,
 *    WMILIB and WppRecorder. The string table holds ONE device name,
 *    \Device\TermInptCDO, with its DOS link.
 * 2. The problem: on a terminal server several users are logged in at once, each with
 *    their own desktop, but there is ONE physical keyboard and ONE mouse. When session
 *    A's user presses a key, that input must go to session A's desktop only - it must
 *    not leak into session B or into the console session. terminpt is the filter on
 *    the input stack that routes physical input to the ACTIVE session.
 *    CDO means Control Device Object, so what it creates is a control device rather
 *    than a functional one: termsrv uses it to say "the active session is now X".
 * 3. Consider the input drivers already done here: kbdhid and mouhid parse HID reports
 *    at the device side, kbdclass and mouclass merge devices at the class layer, and
 *    terminpt routes by session. Only all three together make a complete input stack.
 * 4. One design point worth stating: session routing is not plain forwarding. Input
 *    for a session that is NOT active must be DISCARDED rather than buffered, because
 *    buffered keystrokes would burst out at the moment of a session switch - typing
 *    into the wrong context, which is both a usability and a security problem. That is
 *    also why the routing decision comes from the session manager through the control
 *    device rather than being guessed by the driver.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The routing decision and its data structures.
 *  - The CDO IOCTL set.
 *  - Synchronisation across a session switch.
 *  - Handling several keyboards or mice.
 *  - The interface to win32k.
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

#define TI_POOL_TAG 0x6e697474u   /* 'ttin' */
#define TI_MAX_SESSIONS 16

/* Observed strings. */
static const WCHAR g_ControlDeviceName[] = L"\\Device\\TermInptCDO";
static const WCHAR g_ControlDosName[] = L"\\DosDevices\\TermInptCDO";

/* Where an input event goes. */
typedef enum _TI_ROUTE {
    TiRouteActiveSession = 0,
    TiRouteConsole,
    TiRouteDiscard
} TI_ROUTE;

typedef struct _TI_SESSION {
    ULONG       SessionId;
    ULONG       DeliveredCount;
    BOOLEAN     Attached;
} TI_SESSION, *PTI_SESSION;

typedef struct _TI_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    TI_SESSION      Sessions[TI_MAX_SESSIONS];
    ULONG           SessionCount;
    ULONG           ActiveSessionId;
    ULONG           DiscardedInputs;    /* input for non-active sessions */
    ULONG           TotalInputs;
    BOOLEAN         ConsoleIsActive;
    EX_RUNDOWN_REF  Rundown;
} TI_STATE, *PTI_STATE;

static TI_STATE g_Ti;

/* ------------------------------------------------------------------ */
/* Routing                                                           */
/* ------------------------------------------------------------------ */

/*
 * The routing decision is made per event against the CURRENT active session. Note
 * that a session which is not active does not get its input queued: dropping it is
 * the deliberate choice, because a queue would replay stale keystrokes after a
 * switch.
 * GAP: which session a physical device belongs to when it is hot-plugged.
 */
static TI_ROUTE
TiRouteInput(_Inout_ PTI_STATE State, _In_ ULONG SourceSessionId)
{
    State->TotalInputs++;

    if (State->ConsoleIsActive) {
        return TiRouteConsole;
    }

    if (SourceSessionId != State->ActiveSessionId) {
        State->DiscardedInputs++;
        return TiRouteDiscard;          /* deliberately not buffered */
    }

    return TiRouteActiveSession;
}

static NTSTATUS
TiDeliver(_Inout_ PTI_STATE State, _In_ TI_ROUTE Route)
{
    ULONG i;

    switch (Route) {
    case TiRouteConsole:
        return STATUS_SUCCESS;
    case TiRouteDiscard:
        return STATUS_UNSUCCESSFUL;     /* dropped by design */
    case TiRouteActiveSession:
    default:
        break;
    }

    for (i = 0; i < State->SessionCount; i++) {
        if (State->Sessions[i].SessionId == State->ActiveSessionId &&
            State->Sessions[i].Attached) {
            State->Sessions[i].DeliveredCount++;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Session switching                                                 */
/* ------------------------------------------------------------------ */

/*
 * The switch comes from the session manager through the control device; the driver
 * never decides on its own which session is active.
 * GAP: the synchronisation when a switch races with input in flight.
 */
static NTSTATUS
TiSetActiveSession(_Inout_ PTI_STATE State, _In_ ULONG SessionId, _In_ BOOLEAN Console)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    State->ConsoleIsActive = Console;
    if (!Console) {
        State->ActiveSessionId = SessionId;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

static NTSTATUS
TiAttachSession(_Inout_ PTI_STATE State, _In_ ULONG SessionId)
{
    KIRQL irql;
    PTI_SESSION session;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < State->SessionCount; i++) {
        if (State->Sessions[i].SessionId == SessionId) {
            State->Sessions[i].Attached = TRUE;
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_SUCCESS;
        }
    }
    if (State->SessionCount >= TI_MAX_SESSIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    session = &State->Sessions[State->SessionCount++];
    RtlZeroMemory(session, sizeof(*session));
    session->SessionId = SessionId;
    session->Attached = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TiDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the control IOCTLs - attach a session, set the active one. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
TiPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING dos;
    TI_ROUTE route;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ti, sizeof(g_Ti));
    KeInitializeSpinLock(&g_Ti.Lock);
    ExInitializeRundownProtection(&g_Ti.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_ControlDeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_ControlDosName);

    status = IoCreateDevice(DriverObject, sizeof(TI_STATE), &name,
                            FILE_DEVICE_KEYBOARD, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ti.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Ti;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    /* Two sessions attached, the second active: input belonging to the first must be
     * discarded, not queued. */
    (VOID)TiAttachSession(&g_Ti, 1);
    (VOID)TiAttachSession(&g_Ti, 2);
    (VOID)TiSetActiveSession(&g_Ti, 2, FALSE);

    route = TiRouteInput(&g_Ti, 2);
    (VOID)TiDeliver(&g_Ti, route);
    route = TiRouteInput(&g_Ti, 1);
    (VOID)TiDeliver(&g_Ti, route);

    (VOID)IoWMIRegistrationControl;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = TiDeviceControl;
    return STATUS_SUCCESS;
}
/*
 * qwavedrv.c — Clean-room C reimplementation of Microsoft's QWAVEdrv.sys
 *               ("Microsoft Quality Windows Audio Video Experience (qWave) Support
 *                 Driver", 88 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: only ntoskrnl is imported, and the string table contains \Driver\AFD.
 * 2. That single string explains the design. \Driver\AFD is the object-manager path to the AFD driver
 *    object, so a driver that imports nothing but ntoskrnl still reaches AFD by looking up the driver
 *    and sending it I/O. It cannot import AFD's functions because afd.sys exports no linkable interface -
 *    it IS the socket transport, and clients reach it through device I/O.
 * 3. qWave is Quality Windows Audio Video Experience: the problem it attacks is that a download
 *    saturates a home network and makes audio and video stutter. qWave lets an application DECLARE the
 *    bandwidth it needs, reserves it at the link layer through 802.11 WMM or 802.3 priority, and demotes
 *    bulk traffic accordingly. Which is why it needs sockets of its own - for probing the path and
 *    negotiating - and why it reaches them through AFD.
 * 4. The SDDL is instructive:
 *        D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;IU)(A;;GR;;;UD)
 *    SYSTEM full control, Administrators read/write/execute, but Interactive Users AND user-mode drivers
 *    get READ ONLY. UD appears for the fifth time in this project, after acpiex, msgpioclx, spbcx,
 *    hidspi and sdbus - but this is the first time it is granted read only rather than full control, and
 *    the distinction is the design: anyone may SEE what bandwidth is reserved, while changing a
 *    reservation is an administrator action.
 * 5. The division of labour with pacer (already done here) is the policy/mechanism split again: pacer
 *    shapes the packets with a token bucket and DSCP marking, qWave decides who is entitled to what and
 *    whether the path can honour it.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The reservation negotiation protocol.
 *  - The mapping onto WMM and 802.1p.
 *  - Path probing.
 *  - The interface with pacer.
 *  - Reservation timeout and reclaim.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define QW_POOL_TAG 0x76617771u   /* 'qvaw' */
#define QW_MAX_RESERVATIONS 8

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\QWAVEdrv";
static const WCHAR g_AfdDriverPath[] = L"\\Driver\\AFD";
static const WCHAR g_Sddl[] =
    L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;IU)(A;;GR;;;UD)";

/* Who may do what. The read/write split is the whole security design here. */
typedef enum _QW_PRINCIPAL {
    QwSystem = 0,
    QwAdministrators,
    QwInteractiveUser,              /* read only */
    QwUserModeDriver,               /* read only */
    QwUnknown
} QW_PRINCIPAL;

typedef enum _QW_STATE {
    QwStateRequested = 0,
    QwStateActive,
    QwStateRejected,
    QwStateExpired
} QW_STATE;

/* One bandwidth reservation. */
typedef struct _QW_RESERVATION {
    ULONG       ReservationId;
    ULONG       ProcessId;
    ULONG       RequestedBps;
    ULONG       GrantedBps;
    ULONG       Protocol;           /* which socket type it will use */
    QW_STATE    State;
    ULONG64     ExpiresAtTick;
    BOOLEAN     PathSupportsQos;
} QW_RESERVATION, *PQW_RESERVATION;

typedef struct _QW_STATE_BLOCK {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  AfdDevice;          /* obtained through \Driver\AFD */
    KSPIN_LOCK      Lock;
    QW_RESERVATION  Reservations[QW_MAX_RESERVATIONS];
    ULONG           ReservationCount;
    ULONG64         CurrentTick;
    ULONG           ProbesRun;
    ULONG           DeniedOperations;
    ULONG64         TotalReservedBps;
    EX_RUNDOWN_REF  Rundown;
} QW_STATE_BLOCK, *PQW_STATE_BLOCK;

static QW_STATE_BLOCK g_Qw;

/* ------------------------------------------------------------------ */
/* Access                                                            */
/* ------------------------------------------------------------------ */

/*
 * Reading a reservation is open; changing one is not. That is why IU and UD appear in the ACL at all and
 * why they get GR alone.
 */
static BOOLEAN
QwMayModify(_Inout_ PQW_STATE_BLOCK State, _In_ QW_PRINCIPAL Principal)
{
    if (Principal == QwSystem || Principal == QwAdministrators) {
        return TRUE;
    }
    State->DeniedOperations++;
    return FALSE;
}

static BOOLEAN
QwMayQuery(_In_ QW_PRINCIPAL Principal)
{
    return (Principal != QwUnknown) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* AFD access                                                        */
/* ------------------------------------------------------------------ */

/*
 * AFD is reached by looking up its driver object and sending device I/O, because it exports no callable
 * interface - it is the socket transport, not a library.
 * GAP: the object lookup and the socket open.
 */
static NTSTATUS
QwOpenAfd(_Inout_ PQW_STATE_BLOCK State)
{
    (VOID)g_AfdDriverPath;

    /* GAP: ObReferenceObjectByName(\Driver\AFD) then IoGetDeviceObjectPointer on its device. */
    State->AfdDevice = NULL;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Path probing                                                      */
/* ------------------------------------------------------------------ */

/*
 * A reservation is only meaningful if the path to the peer can honour it, so qWave probes first. A path
 * that cannot carry QoS yields a rejected reservation rather than a silently useless one - the same
 * principle as refusing an unachievable request instead of pretending.
 */
static NTSTATUS
QwProbePath(_Inout_ PQW_STATE_BLOCK State, _Out_ PBOOLEAN SupportsQos)
{
    State->ProbesRun++;
    /* GAP: the probe exchange over the AFD socket. */
    *SupportsQos = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Reservations                                                      */
/* ------------------------------------------------------------------ */

static NTSTATUS
QwRequestReservation(_Inout_ PQW_STATE_BLOCK State, _In_ ULONG ProcessId,
                     _In_ ULONG RequestedBps, _In_ QW_PRINCIPAL Principal,
                     _Out_ PULONG ReservationId)
{
    KIRQL irql;
    PQW_RESERVATION reservation;
    BOOLEAN pathOk = FALSE;

    if (!QwMayModify(State, Principal)) {
        return STATUS_ACCESS_DENIED;
    }

    (VOID)QwProbePath(State, &pathOk);

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ReservationCount >= QW_MAX_RESERVATIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    reservation = &State->Reservations[State->ReservationCount++];
    RtlZeroMemory(reservation, sizeof(*reservation));
    reservation->ReservationId = State->ReservationCount;
    reservation->ProcessId = ProcessId;
    reservation->RequestedBps = RequestedBps;
    reservation->PathSupportsQos = pathOk;
    reservation->State = pathOk ? QwStateActive : QwStateRejected;
    reservation->GrantedBps = pathOk ? RequestedBps : 0;
    reservation->ExpiresAtTick = State->CurrentTick + 60000;
    if (pathOk) {
        State->TotalReservedBps += RequestedBps;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *ReservationId = reservation->ReservationId;
    return pathOk ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

static NTSTATUS
QwQueryReservations(_In_ PQW_STATE_BLOCK State, _In_ QW_PRINCIPAL Principal,
                    _Out_ PULONG64 TotalBps, _Out_ PULONG Count)
{
    if (!QwMayQuery(Principal)) {
        return STATUS_ACCESS_DENIED;
    }
    *TotalBps = State->TotalReservedBps;
    *Count = State->ReservationCount;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
QwPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG reservationId = 0;
    ULONG64 totalBps = 0;
    ULONG count = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Qw, sizeof(g_Qw));
    KeInitializeSpinLock(&g_Qw.Lock);
    ExInitializeRundownProtection(&g_Qw.Rundown);
    g_Qw.CurrentTick = 1000;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Qw.Self = deviceObject;

    (VOID)QwOpenAfd(&g_Qw);

    /* An administrator reserves 2 Mbit/s for a video stream; a user reads the total; a user is refused. */
    (VOID)QwRequestReservation(&g_Qw, 4242, 2000000, QwAdministrators, &reservationId);
    (VOID)QwQueryReservations(&g_Qw, QwInteractiveUser, &totalBps, &count);
    (VOID)QwRequestReservation(&g_Qw, 4242, 2000000, QwInteractiveUser, &reservationId);

    (VOID)g_Sddl;
    (VOID)IoValidateDeviceIoControlAccess;
    /* The AFD interface and the IOCTL set are GAPs: afd.h is not in this header set, so they are recorded
     * rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = QwPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = QwPassThrough;
    return STATUS_SUCCESS;
}
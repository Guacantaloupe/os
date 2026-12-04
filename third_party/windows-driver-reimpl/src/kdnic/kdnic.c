/*
 * kdnic.c — Clean-room C reimplementation of Microsoft's kdnic.sys
 *            ("Microsoft Kernel Debugger Network Miniport")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Kernel Debugger Network Miniport"; three DLLs -
 *    ntoskrnl, NDIS and WDFLDR (KMDF).
 * 2. KDNET is the Windows 8+ way of debugging over a network card. The difficulty is
 *    that during debugging the normal network stack cannot be relied on - the driver
 *    may already be broken, the protocol stack may never have started. So the traffic
 *    needs a bare path. That is what kdnic gives it: it registers as an NDIS MINIPORT,
 *    but its upper edge is not TCP/IP, it is the debugger transport. Frames go straight
 *    from the miniport to the card.
 * 3. The strings show the compatibility story:
 *      KDNET\KDNIC is the service and registry path.
 *      KDNIC\Legacy, UseLegacyKdnic, KdNicLegacyEnumerator and "KdNic legacy device"
 *          exist because the older mechanism enumerated the debug card as a legacy
 *          device; the modern one uses an NDIS miniport, but the old route is kept.
 *      UseLegacyKdnic is therefore an escape hatch: if the modern miniport fails on a
 *          particular card, fall back. This is the fourth switch of that shape in this
 *          project, after pacer's DisableRecursionFix, tdx's
 *          TdxPrematureConnectIndDisabled and battc's
 *          BatteryAcDcUpdateStormPingWindowMilliSec.
 *      TimerResolution governs the retransmit period, which matters because the debug
 *          channel is lossy and has no other recovery mechanism.
 * 4. The binding constraint: this path must work at any moment, including with the
 *    driver broken, memory exhausted and interrupts disabled. So it cannot use the full
 *    NDIS machinery - only a minimal send and receive.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The KDNET frame format.
 *  - How legacy enumeration differs from the modern one.
 *  - The actual timer resolution value.
 *  - The interface to kdnet.dll.
 *  - Card selection when there are several.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define KN_POOL_TAG 0x636e646bu   /* 'kdnc' */
#define KN_MAX_FRAME 1514

/* Observed strings. */
static const WCHAR g_ServiceKey[] = L"KDNET\\KDNIC";
static const WCHAR g_LegacyKey[] = L"KDNIC\\Legacy";
static const WCHAR g_ValueUseLegacy[] = L"UseLegacyKdnic";
static const WCHAR g_ValueTimerResolution[] = L"TimerResolution";
static const WCHAR g_ValueCharacteristics[] = L"Characteristics";
static const WCHAR g_LegacyEnumerator[] = L"KdNicLegacyEnumerator";
static const WCHAR g_LegacyDevice[] = L"KdNic legacy device";

/* Two ways to expose the debug card; the legacy one is the fallback. */
typedef enum _KN_ENUMERATION {
    KnEnumMiniport = 0,         /* NDIS miniport with the debugger above it */
    KnEnumLegacy                /* legacy device enumeration */
} KN_ENUMERATION;

typedef struct _KN_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    KN_ENUMERATION  Mode;
    ULONG           TimerResolution;
    ULONG           Characteristics;
    ULONG           FramesSent;
    ULONG           FramesReceived;
    ULONG           SendFailures;
    ULONG           Retransmits;
    BOOLEAN         MiniportRegistered;
    BOOLEAN         LinkUp;
    EX_RUNDOWN_REF  Rundown;
} KN_STATE, *PKN_STATE;

static KN_STATE g_Kn;

/* ------------------------------------------------------------------ */
/* Mode selection                                                    */
/* ------------------------------------------------------------------ */

/*
 * The fallback exists because a debug channel that does not work is worse than useless:
 * you cannot debug the debugger. If the miniport route is unavailable, the legacy
 * enumeration is tried instead.
 * GAP: what actually decides that the miniport route failed.
 */
static NTSTATUS
KnSelectMode(_Inout_ PKN_STATE State, _In_ BOOLEAN UseLegacy)
{
    State->Mode = UseLegacy ? KnEnumLegacy : KnEnumMiniport;

    if (State->Mode == KnEnumLegacy) {
        (VOID)g_LegacyKey;
        (VOID)g_LegacyEnumerator;
        (VOID)g_LegacyDevice;
        return STATUS_SUCCESS;
    }

    /* The miniport registration itself is a GAP: ndis.h is not in this header set. */
    State->MiniportRegistered = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Bare send / receive                                               */
/* ------------------------------------------------------------------ */

/*
 * No protocol stack, no ARP, no checksum offload: a KDNET frame goes out as it is.
 * That minimalism is the requirement, not an optimisation - the debug path must work
 * when nothing else does.
 * GAP: the frame format and the card-level transmit call.
 */
static NTSTATUS
KnSendFrame(_Inout_ PKN_STATE State, _In_reads_(Length) const UCHAR *Frame, _In_ ULONG Length)
{
    if (Frame == NULL || Length == 0 || Length > KN_MAX_FRAME) {
        return STATUS_UNSUCCESSFUL;
    }
    if (!State->MiniportRegistered && State->Mode == KnEnumMiniport) {
        State->SendFailures++;
        return STATUS_NOT_SUPPORTED;
    }

    /* GAP: the transmit on the underlying card. */
    State->FramesSent++;
    return STATUS_SUCCESS;
}

static NTSTATUS
KnReceiveFrame(_Inout_ PKN_STATE State, _Out_writes_(Capacity) UCHAR *Frame,
               _In_ ULONG Capacity, _Out_ PULONG Received)
{
    if (Frame == NULL || Capacity < KN_MAX_FRAME || Received == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    /* GAP: the receive drain. Nothing to hand up if the link is down. */
    *Received = 0;
    if (!State->LinkUp) {
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Timer                                                             */
/* ------------------------------------------------------------------ */

/*
 * The debug channel has no other recovery mechanism, so the retransmit timer is the
 * only thing standing between a lost frame and a hung debugger session.
 */
static VOID
KnOnTimer(_Inout_ PKN_STATE State)
{
    if (!State->LinkUp) {
        return;
    }
    /* GAP: check for unacknowledged frames and resend. */
    (VOID)g_ValueTimerResolution;
    (VOID)State->TimerResolution;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
KnPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR frame[64];
    ULONG received = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Kn, sizeof(g_Kn));
    KeInitializeSpinLock(&g_Kn.Lock);
    ExInitializeRundownProtection(&g_Kn.Rundown);
    g_Kn.TimerResolution = 1000;        /* provisional */
    g_Kn.LinkUp = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Kn.Self = deviceObject;

    /* Modern route first; the legacy flag comes from the registry. */
    (VOID)KnSelectMode(&g_Kn, FALSE);
    RtlZeroMemory(frame, sizeof(frame));
    (VOID)KnSendFrame(&g_Kn, frame, sizeof(frame));
    (VOID)KnReceiveFrame(&g_Kn, frame, KN_MAX_FRAME, &received);
    KnOnTimer(&g_Kn);

    (VOID)g_ServiceKey;
    (VOID)g_ValueUseLegacy;
    (VOID)g_ValueCharacteristics;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = KnPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KnPassThrough;
    return STATUS_SUCCESS;
}
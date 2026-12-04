/*
 * usbehci.c — Clean-room C reimplementation of Microsoft's usbehci.sys
 *              ("EHCI eUSB Miniport Driver", 139 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "EHCI eUSB Miniport Driver"; three DLLs - ntoskrnl, HAL and USBPORT. eUSB means embedded
 *    USB, so this also covers controllers soldered to the board rather than exposed on a port.
 * 2. It completes FOUR generations of USB host controller here: usbuhci and usbohci for USB 1.1 at 12 Mb/s, this for
 *    USB 2.0 at 480 Mb/s, and usbxhci (round 233) for USB 3.x.
 * 3. The tuning parameters are the largest set in any USB driver in this project, and read in order they are almost
 *    entirely workarounds for known hardware defects: MissedMicroframePerSecRetryCount, HcSoftPerSecRetryCount,
 *    NoInterlockedOpOnCommonBuffers, NakReloadCount, EnHcSoftRetry, IntegratedTTType, SlotsPerEndpoint,
 *    EnHcAsyncIdle and EnHcPeriodicIdle - and DisableAMDAsyncQhCache, which names a VENDOR because its asynchronous
 *    queue head cache is broken and has to be turned off.
 * 4. Three technical facts fall out of that list. MissedMicroframePerSecRetryCount admits that missing microframes is
 *    NORMAL rather than exceptional, since a 125 microsecond frame can be lost to bus contention and a periodic
 *    transfer then loses data. IntegratedTTType covers the transaction translator, which is what lets a USB 2.0 host
 *    reach a 1.1 device through a 2.0 hub by translating low-speed transactions into high-speed ones, and integrated
 *    translators behave differently per vendor. And the AMD switch is the second vendor-specific workaround recorded
 *    here, after the SoC patch tables in IntelPMT and intelppm - a company's name in a driver is the plainest
 *    evidence of a hardware bug.
 * 5. USBPORT is the class driver for host controllers: it owns bandwidth allocation and endpoint management, and the
 *    miniport owns registers. That gives this project three mechanisms for sharing driver logic - KMDF class
 *    extensions (SerCx, spbcx, UcmCx), WDM class-plus-miniport (USBPORT, storport, sdbus) and plain libraries (usbd,
 *    cng) - all the same idea in different packaging.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The EHCI queue structures (QH and qTD).
 *  - Microframe scheduling.
 *  - Transaction translator configuration.
 *  - What the AMD workaround actually avoids.
 *  - Port power management.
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

#define EH_POOL_TAG 0x68636575u   /* 'uech' */
#define EH_MICROFRAME_US 125        /* USB 2.0 promises this and often misses it */
#define EH_MAX_QH 16
#define EH_MAX_TT 4

/* Observed strings, one per hardware workaround. */
static const WCHAR g_ValueMissedMicroframe[] = L"MissedMicroframePerSecRetryCount";
static const WCHAR g_ValueSoftRetry[] = L"HcSoftPerSecRetryCount";
static const WCHAR g_ValueNoInterlocked[] = L"NoInterlockedOpOnCommonBuffers";
static const WCHAR g_ValueNakReload[] = L"NakReloadCount";
static const WCHAR g_ValueEnHcSoftRetry[] = L"EnHcSoftRetry";
static const WCHAR g_ValueIntegratedTT[] = L"IntegratedTTType";
static const WCHAR g_ValueDisableAmdQh[] = L"DisableAMDAsyncQhCache";
static const WCHAR g_ValueSlotsPerEndpoint[] = L"SlotsPerEndpoint";
static const WCHAR g_ValueEnHcAsyncIdle[] = L"EnHcAsyncIdle";
static const WCHAR g_ValueEnHcPeriodicIdle[] = L"EnHcPeriodicIdle";

/* The two schedules EHCI keeps. */
typedef enum _EH_SCHEDULE {
    EhScheduleAsync = 0,            /* bulk and control: queue heads chained */
    EhSchedulePeriodic             /* interrupt and isochronous: frame list */
} EH_SCHEDULE;

/* A queue head: EHCI's unit of scheduled work. */
typedef struct _EH_QH {
    ULONG       QhAddress;
    EH_SCHEDULE Schedule;
    UCHAR       EndpointAddress;
    USHORT      MaxPacket;
    ULONG       QueueDepth;
    ULONG       Completed;
    BOOLEAN     Active;
} EH_QH, *PEH_QH;

/* An integrated transaction translator, which differs per vendor. */
typedef struct _EH_TT {
    ULONG   TtType;
    ULONG   HubAddress;
    ULONG   PortCount;
    BOOLEAN Integrated;
} EH_TT, *PEH_TT;

typedef struct _EH_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    EH_QH           QueueHeads[EH_MAX_QH];
    ULONG           QhCount;
    EH_TT           Translators[EH_MAX_TT];
    ULONG           TtCount;
    ULONG           MissedMicroframes;
    ULONG           MicroframeRetries;
    ULONG           NakReloads;
    ULONG           SoftRetries;
    ULONG           VendorWorkarounds;   /* how many errata this platform needs */
    ULONG64         CurrentMicroframe;
    BOOLEAN         AmdQhCacheDisabled;
    BOOLEAN         AsyncIdle;
    BOOLEAN         PeriodicIdle;
    EX_RUNDOWN_REF  Rundown;
} EH_STATE, *PEH_STATE;

static EH_STATE g_Eh;

/* ------------------------------------------------------------------ */
/* Workarounds                                                       */
/* ------------------------------------------------------------------ */

/*
 * Each of these exists because some silicon gets it wrong. The AMD one is the most explicit: a named vendor's
 * asynchronous queue head cache is broken, so it is disabled. Naming a company in a driver is the plainest possible
 * evidence of a hardware defect.
 * GAP: which chips need which workaround, and the register writes behind them.
 */
static VOID
EhApplyWorkarounds(_Inout_ PEH_STATE State, _In_ BOOLEAN IsAmd, _In_ ULONG IntegratedTtType)
{
    State->VendorWorkarounds = 0;

    if (IsAmd) {
        State->AmdQhCacheDisabled = TRUE;
        State->VendorWorkarounds++;
    }
    if (IntegratedTtType != 0) {
        State->Translators[State->TtCount].TtType = IntegratedTtType;
        State->Translators[State->TtCount].Integrated = TRUE;
        State->TtCount++;
        State->VendorWorkarounds++;
    }

    (VOID)g_ValueDisableAmdQh;
    (VOID)g_ValueIntegratedTT;
    (VOID)g_ValueNakReload;
    (VOID)g_ValueSlotsPerEndpoint;
    (VOID)g_ValueEnHcSoftRetry;
    (VOID)g_ValueNoInterlocked;
}

/* ------------------------------------------------------------------ */
/* Queue heads                                                       */
/* ------------------------------------------------------------------ */

static NTSTATUS
EhAddQueueHead(_Inout_ PEH_STATE State, _In_ EH_SCHEDULE Schedule, _In_ UCHAR EndpointAddress,
               _In_ USHORT MaxPacket, _Out_ PULONG QhIndex)
{
    KIRQL irql;
    PEH_QH qh;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->QhCount >= EH_MAX_QH) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    qh = &State->QueueHeads[State->QhCount++];
    RtlZeroMemory(qh, sizeof(*qh));
    qh->Schedule = Schedule;
    qh->EndpointAddress = EndpointAddress;
    qh->MaxPacket = MaxPacket;
    qh->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *QhIndex = State->QhCount - 1;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Microframes                                                       */
/* ------------------------------------------------------------------ */

/*
 * A microframe is 125 microseconds, and missing one is normal - bus contention or arbitration delay does it. For a
 * periodic transfer a missed microframe IS lost data, so EHCI needs a retry mechanism rather than an error path. That
 * is why the retry count is a tunable: the right number depends on how badly a given platform misses them.
 * GAP: the frame list and the interrupter's accounting.
 */
static NTSTATUS
EhAdvanceMicroframe(_Inout_ PEH_STATE State, _In_ BOOLEAN Missed)
{
    State->CurrentMicroframe++;

    if (Missed) {
        State->MissedMicroframes++;
        State->MicroframeRetries++;
        if (State->MicroframeRetries > 3) {
            State->SoftRetries++;
            (VOID)g_ValueSoftRetry;
            return STATUS_UNSUCCESSFUL;     /* give up on this slot rather than spin */
        }
        (VOID)g_ValueMissedMicroframe;
        return STATUS_SUCCESS;
    }

    State->MicroframeRetries = 0;
    (VOID)EH_MICROFRAME_US;
    return STATUS_SUCCESS;
}

/*
 * A NAK is the device saying "not ready yet", and it is routine rather than an error: a hub, a keyboard or a slow
 * device NAKs constantly. The reload count is how many times the queue head is re-armed before the transfer gives up.
 */
static VOID
EhOnNak(_Inout_ PEH_STATE State)
{
    State->NakReloads++;
    (VOID)g_ValueNakReload;
}

/* ------------------------------------------------------------------ */
/* Idle                                                              */
/* ------------------------------------------------------------------ */

/*
 * The two schedules idle independently: if no bulk traffic is queued the asynchronous schedule can be parked while the
 * periodic one keeps running for the interrupt endpoints that must never stall.
 */
static VOID
EhSetIdle(_Inout_ PEH_STATE State, _In_ EH_SCHEDULE Schedule, _In_ BOOLEAN Idle)
{
    if (Schedule == EhScheduleAsync) {
        State->AsyncIdle = Idle;
        (VOID)g_ValueEnHcAsyncIdle;
    } else {
        State->PeriodicIdle = Idle;
        (VOID)g_ValueEnHcPeriodicIdle;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
EhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG qhIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Eh, sizeof(g_Eh));
    KeInitializeSpinLock(&g_Eh.Lock);
    ExInitializeRundownProtection(&g_Eh.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Eh.Self = deviceObject;

    /* An AMD chipset with an integrated translator, so both workarounds apply. */
    EhApplyWorkarounds(&g_Eh, TRUE, 2);
    (VOID)EhAddQueueHead(&g_Eh, EhScheduleAsync, 0x81, 512, &qhIndex);
    (VOID)EhAddQueueHead(&g_Eh, EhSchedulePeriodic, 0x82, 64, &qhIndex);

    (VOID)EhAdvanceMicroframe(&g_Eh, TRUE);     /* a missed microframe: retried */
    (VOID)EhAdvanceMicroframe(&g_Eh, FALSE);
    EhOnNak(&g_Eh);
    EhSetIdle(&g_Eh, EhScheduleAsync, TRUE);

    /* The USBPORT miniport registration is a GAP: usbbus.h is not in this header set, so it is recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = EhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = EhPassThrough;
    return STATUS_SUCCESS;
}
/*
 * microsoft_bluetooth_avrcptransport.c — Clean-room C reimplementation of Microsoft's
 *    Microsoft.Bluetooth.AvrcpTransport.sys ("Microsoft Bluetooth Avrcp Transport Driver",
 *    124 KB, recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: KMDF with btampm imported, nineteen Unicode strings and seventy-nine ASCII symbols. The symbols name AvrcpTransportDevice, AvrcpTransportDeviceService,
 *    AvrcpTransportDeviceReadQueue, FILE_OBJECT_CONTEXT and CONTROL_BRB_WORKITEM_CONTEXT, plus a MAC-address printf format.
 * 2. So AVRCP is exposed as a READABLE FILE OBJECT: user mode calls ReadFile and receives the headset button presses as a byte stream, with BRB work items carrying the control
 *    requests. Protocol events become a byte stream, as hidbth turns HID reports into one.
 * 3. AVRCP is the control half of Bluetooth audio, paired with A2DP which carries the stream - two L2CAP channels, two drivers, one user experience. The user sees one audio device
 *    because bthenum puts them in one container.
 * 4. The MAC printf format means instances are keyed by device address: one headset, one instance.
 * 5. The bucket counter appears for the NINTH time here, within two rounds of the eighth at wini3ctarget - which settles beyond argument that it is pulled in indiscriminately.
 *    TELASSERT appears alongside it, so a 124 KB driver carries two separate internal diagnostic facilities.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The AVRCP command set.
 *  - The event stream format.
 *  - The btampm interface.
 *  - Absolute volume, which AVRCP 1.4 added.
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

#define AV_POOL_TAG 0x63767261u   /* 'arvc' */
#define AV_MAX_EVENTS 8

/* Observed strings: the MAC format, and the two internal diagnostic facilities. */
static const WCHAR g_MacFormat[] = L"%02.2x%02.2x%02.2x%02.2x%02.2x%02.2x";
static const WCHAR g_KmdfLibrary[] = L"KmdfLibrary";
static const WCHAR g_TelemetryAssert[] = L"TELASSERT";
static const char g_BucketAssert[] = "AssertWithArgs";
static const char g_BucketHits[] = "totalHits";
static const char g_SymReadQueue[] = "AvrcpTransportDeviceReadQueue";
static const char g_SymBrb[] = "CONTROL_BRB_WORKITEM_CONTEXT";

/* A button event, which is what the file object delivers to user mode. */
typedef struct _AV_EVENT {
    ULONG       EventId;
    UCHAR       OperationId;        /* play, pause, next, volume up */
    UCHAR       State;              /* pressed or released */
    ULONG64     Timestamp;
    BOOLEAN     Delivered;
    BOOLEAN     Active;
} AV_EVENT, *PAV_EVENT;

typedef struct _AV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AV_EVENT        Events[AV_MAX_EVENTS];
    ULONG           EventCount;
    ULONG           DeviceAddress;  /* keyed by MAC: one headset, one instance */
    ULONG           Reads;
    ULONG           Waits;          /* a read with nothing queued must pend */
    ULONG           AssertFailures;
    ULONG           BucketHits;
    BOOLEAN         StreamOpen;
    EX_RUNDOWN_REF  Rundown;
} AV_STATE, *PAV_STATE;

static AV_STATE g_Av;

/* ------------------------------------------------------------------ */
/* Events                                                            */
/* ------------------------------------------------------------------ */

/*
 * Events are queued rather than pushed, because the file object model is pull-based: user mode asks and the driver answers, so a read with nothing queued has to wait.
 * GAP: the AVRCP command set and the event stream format.
 */
static NTSTATUS
AvQueueEvent(_Inout_ PAV_STATE State, _In_ UCHAR OperationId, _In_ UCHAR PressState, _In_ ULONG64 Now,
             _Out_ PULONG EventId)
{
    KIRQL irql;
    PAV_EVENT ev;

    if (OperationId == 0) {
        State->AssertFailures++;
        (VOID)g_BucketAssert;
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (!State->StreamOpen) {
        /* No stream means no events: AVRCP rides the same link as A2DP. */
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_UNSUCCESSFUL;
    }
    if (State->EventCount >= AV_MAX_EVENTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        State->BucketHits++;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ev = &State->Events[State->EventCount++];
    RtlZeroMemory(ev, sizeof(*ev));
    ev->EventId = State->EventCount;
    ev->OperationId = OperationId;
    ev->State = PressState;
    ev->Timestamp = Now;
    ev->Active = TRUE;
    *EventId = ev->EventId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_SymReadQueue;
    (VOID)g_SymBrb;
    return STATUS_SUCCESS;
}

/*
 * A read drains one event. Returning nothing-available rather than blocking is deliberate: blocking belongs to the file object layer, not to this dispatch.
 */
static NTSTATUS
AvReadEvent(_Inout_ PAV_STATE State, _Out_ PUCHAR OperationId, _Out_ PUCHAR PressState)
{
    ULONG i;

    State->Reads++;
    for (i = 0; i < State->EventCount; i++) {
        PAV_EVENT ev = &State->Events[i];

        if (!ev->Active || ev->Delivered) {
            continue;
        }
        *OperationId = ev->OperationId;
        *PressState = ev->State;
        ev->Delivered = TRUE;
        ev->Active = FALSE;
        return STATUS_SUCCESS;
    }
    /* Nothing queued: the caller must pend its IRP. */
    State->Waits++;
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Binding                                                           */
/* ------------------------------------------------------------------ */

/*
 * The instance is keyed by the device MAC address, which is what the printf format in the strings is for: one headset, one instance, and no confusion when two are paired.
 */
static NTSTATUS
AvBindDevice(_Inout_ PAV_STATE State, _In_ ULONG DeviceAddress, _Out_ PBOOLEAN NewInstance)
{
    if (DeviceAddress == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->DeviceAddress != 0 && State->DeviceAddress != DeviceAddress) {
        /* Already bound to a different headset. */
        return STATUS_ACCESS_DENIED;
    }
    *NewInstance = (State->DeviceAddress == 0);
    State->DeviceAddress = DeviceAddress;
    (VOID)g_MacFormat;
    (VOID)g_KmdfLibrary;
    (VOID)g_TelemetryAssert;
    (VOID)g_BucketHits;
    return STATUS_SUCCESS;
}

static VOID
AvSetStreamOpen(_Inout_ PAV_STATE State, _In_ BOOLEAN Open)
{
    State->StreamOpen = Open;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */
static NTSTATUS NTAPI
AvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG eventId = 0;
    BOOLEAN isNew = FALSE;
    UCHAR op = 0;
    UCHAR press = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Av, sizeof(g_Av));
    KeInitializeSpinLock(&g_Av.Lock);
    ExInitializeRundownProtection(&g_Av.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Av.Self = deviceObject;

    /* A headset bound by MAC, its A2DP stream opened, a press and a release queued, then one read draining the first. */
    (VOID)AvBindDevice(&g_Av, 0x00112233, &isNew);
    AvSetStreamOpen(&g_Av, TRUE);
    (VOID)AvQueueEvent(&g_Av, 1 /* play */, 1, 100, &eventId);
    (VOID)AvQueueEvent(&g_Av, 1, 0, 150, &eventId);
    (VOID)AvReadEvent(&g_Av, &op, &press);

    /* The AVRCP command set, the event format and the btampm interface are GAPs: the profile is public but the Windows interface to it is not, so they are recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AvPassThrough;
    return STATUS_SUCCESS;
}

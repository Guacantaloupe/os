/*
 * spbcx.c — Clean-room C reimplementation of Microsoft's spbcx.sys
 *            ("SPB Class Extension")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "SPB Class Extension"; three DLLs - ntoskrnl, WDFLDR and WppRecorder.
 *    Strings: \Device\SpbCx, \Device\RESOURCE_HUB (with and without a trailing slash), an SDDL that
 *    grants UD, and SPBCLIENT.
 * 2. SPB is Simple Peripheral Bus - the collective name for I2C, SPI and UART - and spbcx is their
 *    single class extension. It is the bus counterpart of GpioClx, done one round earlier:
 *        device drivers (touch, sensors, EEPROM)
 *            ^ SPB requests
 *        SpbCx  - request queueing, locking, power, target-device management
 *            ^
 *        vendor SPB controller miniports
 * 3. SPBCLIENT names the clients: the drivers of devices that hang off an SPB. The class extension
 *    marks and matches them with this string.
 * 4. The SDDL granting UD is the same design seen in acpiex (round 156) and msgpioclx (round 210),
 *    and together the three form the most complete resource-authorisation chain in this project:
 *        acpiex creates \Device\RESOURCE_HUB and grants UD
 *          msgpioclx asks it for GPIO pins
 *          spbcx asks it for bus resources
 *    Both GPIO and SPB are ACPI-declared resources, and user-mode drivers must be able to reach
 *    them, which is exactly why that grant exists.
 * 5. One pattern worth naming: a shared serial bus has to be serialised, and this is the third time
 *    it appears here - HardwareRequestQueue in ucmtcpcicx, the request queue here, and the command
 *    queue with master/slave selection in ataport. It is not a coincidence; it is the physical
 *    constraint of one wire with several targets.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The client interface definition.
 *  - The target device parameter structure.
 *  - Request queue fairness.
 *  - Power state transitions.
 *  - The miniport callback set.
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

#define SB_POOL_TAG 0x78636273u   /* 'sbcs' */
#define SB_MAX_TARGETS 8
#define SB_MAX_REQUESTS 16

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\SpbCx";
static const WCHAR g_ResourceHub[] = L"\\Device\\RESOURCE_HUB";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)";
static const WCHAR g_ClientTag[] = L"SPBCLIENT";

typedef enum _SB_BUS_TYPE {
    SbBusI2c = 0,
    SbBusSpi,
    SbBusUart
} SB_BUS_TYPE;

/* A device on the bus. Its address, speed and polarity are negotiated, not free. */
typedef struct _SB_TARGET {
    ULONG       TargetId;
    ULONG       Address;            /* I2C slave address, or SPI chip select */
    ULONG       MaxClockHz;
    ULONG       Polarity;
    BOOLEAN     Connected;
} SB_TARGET, *PSB_TARGET;

/* One queued transfer. I2C is one wire, so these cannot overlap. */
typedef struct _SB_REQUEST {
    ULONG   RequestId;
    ULONG   TargetId;
    ULONG   Length;
    BOOLEAN Completed;
    BOOLEAN IsLockRequest;          /* the sequence lock, not a transfer */
} SB_REQUEST, *PSB_REQUEST;

typedef struct _SB_CONTROLLER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SB_BUS_TYPE     BusType;
    SB_TARGET       Targets[SB_MAX_TARGETS];
    ULONG           TargetCount;
    SB_REQUEST      Requests[SB_MAX_REQUESTS];
    ULONG           RequestCount;
    ULONG           Transfers;
    ULONG           Rejected;
    BOOLEAN         ResourcesAcquired;
    BOOLEAN         PoweredOn;
    EX_RUNDOWN_REF  Rundown;
} SB_CONTROLLER, *PSB_CONTROLLER;

static SB_CONTROLLER g_Sb;

/* ------------------------------------------------------------------ */
/* Resources                                                         */
/* ------------------------------------------------------------------ */

/*
 * The bus resources come from the ACPI resource hub, the same road GPIO takes.
 * GAP: the request message and the descriptor format.
 */
static NTSTATUS
SbAcquireResources(_Inout_ PSB_CONTROLLER State, _In_ SB_BUS_TYPE BusType)
{
    State->BusType = BusType;
    State->ResourcesAcquired = TRUE;
    (VOID)g_ResourceHub;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Targets                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS
SbAddTarget(_Inout_ PSB_CONTROLLER State, _In_ ULONG TargetId, _In_ ULONG Address,
            _In_ ULONG MaxClockHz, _In_ ULONG Polarity)
{
    KIRQL irql;
    PSB_TARGET target;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TargetCount >= SB_MAX_TARGETS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    target = &State->Targets[State->TargetCount++];
    RtlZeroMemory(target, sizeof(*target));
    target->TargetId = TargetId;
    target->Address = Address;
    target->MaxClockHz = MaxClockHz;
    target->Polarity = Polarity;
    target->Connected = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ClientTag;
    (VOID)g_DeviceName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Queueing                                                          */
/* ------------------------------------------------------------------ */

/*
 * One wire, many targets: the requests have to be ordered. A lock request is part of the same
 * queue because a client doing a read-then-write sequence must not have another client's transfer
 * slipped in between - a mistake that looks like a flaky device rather than a driver bug.
 * GAP: fairness and how the lock is granted.
 */
static NTSTATUS
SbQueueRequest(_Inout_ PSB_CONTROLLER State, _In_ ULONG TargetId, _In_ ULONG Length,
               _In_ BOOLEAN IsLock, _Out_ PULONG RequestId)
{
    KIRQL irql;
    PSB_REQUEST request;
    ULONG i;
    BOOLEAN targetKnown = FALSE;

    if (!State->ResourcesAcquired || !State->PoweredOn) {
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->TargetCount; i++) {
        if (State->Targets[i].TargetId == TargetId && State->Targets[i].Connected) {
            targetKnown = TRUE;
            break;
        }
    }
    if (!targetKnown) {
        State->Rejected++;
        return STATUS_INVALID_PARAMETER;    /* no such device on this bus */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RequestCount >= SB_MAX_REQUESTS) {
        State->Rejected++;
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    request = &State->Requests[State->RequestCount++];
    RtlZeroMemory(request, sizeof(*request));
    request->RequestId = State->RequestCount;
    request->TargetId = TargetId;
    request->Length = Length;
    request->IsLockRequest = IsLock;
    KeReleaseSpinLock(&State->Lock, irql);

    if (!IsLock) {
        State->Transfers++;
    }
    *RequestId = request->RequestId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power                                                             */
/* ------------------------------------------------------------------ */

/*
 * An SPB controller can be powered down between transfers, and a request queued while it is off
 * must be refused rather than silently dropped - otherwise the client waits forever for a
 * completion that will never come.
 */
static NTSTATUS
SbSetPower(_Inout_ PSB_CONTROLLER State, _In_ BOOLEAN On)
{
    State->PoweredOn = On;
    if (!On) {
        State->RequestCount = 0;        /* nothing may be pending across a power transition */
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG requestId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sb, sizeof(g_Sb));
    KeInitializeSpinLock(&g_Sb.Lock);
    ExInitializeRundownProtection(&g_Sb.Rundown);
    g_Sb.PoweredOn = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sb.Self = deviceObject;

    /* An I2C bus with a touch controller and a sensor, then a lock + transfer + a bad target. */
    (VOID)SbAcquireResources(&g_Sb, SbBusI2c);
    (VOID)SbAddTarget(&g_Sb, 1, 0x2C, 400000, 0);    /* touch controller at 400 kHz */
    (VOID)SbAddTarget(&g_Sb, 2, 0x68, 100000, 0);    /* sensor at 100 kHz */
    (VOID)SbQueueRequest(&g_Sb, 1, 0, TRUE, &requestId);
    (VOID)SbQueueRequest(&g_Sb, 1, 32, FALSE, &requestId);
    (VOID)SbQueueRequest(&g_Sb, 9, 8, FALSE, &requestId);   /* no such target */

    (VOID)SbSetPower(&g_Sb, TRUE);
    (VOID)g_Sddl;
    /* The KMDF registration and the miniport callback table are GAPs: spbcx.h is not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SbPassThrough;
    return STATUS_SUCCESS;
}
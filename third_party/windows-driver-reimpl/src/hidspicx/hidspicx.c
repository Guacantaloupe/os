/*
 * hidspicx.c — Clean-room C reimplementation of Microsoft's HidSpiCx.sys
 *               ("HidSpi KMDF Class Extension", 128 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "HidSpi KMDF Class Extension"; three DLLs - ntoskrnl, WDFLDR and WppRecorder.
 * 2. It is the class extension for hidspi (round 212), which is the transport client: this file owns the HIDSPI
 *    protocol - headers, segmentation, multi-packet transfers - while hidspi only performs a SPI transaction. It makes
 *    SEVEN class extensions in this project, and unlike SerCx or BthCoreCx, which expose a single global device, this
 *    one creates one control device per instance, which is what the %u in \Device\HidSpiCx%u is for.
 * 3. UseD3HotPowerPolicy and MaxPowerOnTime are the power story of a touch digitizer. A touchscreen must respond at
 *    any moment yet cannot be powered all the time. D3hot means the device is off but the bus can still wake it, at a
 *    cost of ten to twenty milliseconds of wake latency - noticeable, acceptable. MaxPowerOnTime is the other half:
 *    too short and every keystroke pays the wake penalty, too long and the battery pays for it.
 * 4. HID on SPI exists because laptop touchscreens and touchpads attach over I2C or SPI, not USB. SPI differs from
 *    I2C in ways the protocol must absorb: it is full duplex, so a read can be issued while writing; it has no
 *    addressing, only chip select; and it is much faster. The cost is that SPI has no acknowledgement at all - I2C has
 *    ACK/NACK - so HIDSPI has to carry its own checks and retries at the protocol layer.
 * 5. The %s,#%d;%s format string is recorded as a gap rather than guessed at: it looks like an encoded report or ETW
 *    field list, and the evidence is not there to say which.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The HIDSPI header format.
 *  - Segmentation and reassembly.
 *  - The power state machine.
 *  - Interrupt handling.
 *  - What that format string is for.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_DATA_ERROR
#define STATUS_DEVICE_DATA_ERROR ((NTSTATUS)0xC000009CL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define HS_POOL_TAG 0x73696868u   /* 'hhsi' */
#define HS_MAX_INSTANCES 4
#define HS_MAX_SEGMENT 256
#define HS_MAX_PAYLOAD 1024

/* Observed strings. */
static const WCHAR g_DeviceNameFormat[] = L"\\Device\\HidSpiCx%u";
static const WCHAR g_DeviceDescription[] = L"HIDSPI Device";
static const WCHAR g_ValueD3Hot[] = L"UseD3HotPowerPolicy";
static const WCHAR g_ValueMaxPowerOn[] = L"MaxPowerOnTime";

/* Power states that matter for a digitizer. */
typedef enum _HS_POWER {
    HsPowerD0 = 0,                  /* on and reporting */
    HsPowerD3Hot                    /* off, but the bus can wake it */
} HS_POWER;

/* One HID-over-SPI instance. */
typedef struct _HS_INSTANCE {
    ULONG       InstanceId;
    ULONG       ControlDeviceNumber;    /* the %u in \Device\HidSpiCx%u */
    HS_POWER    Power;
    ULONG       MaxPowerOnTimeMs;
    ULONG64     StayedOnMs;
    ULONG       ReportsReceived;
    ULONG       SegmentsReassembled;
    ULONG       ChecksumErrors;
    ULONG       WakeCount;
    BOOLEAN     UseD3Hot;
    BOOLEAN     InterruptPending;
} HS_INSTANCE, *PHS_INSTANCE;

typedef struct _HS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    HS_INSTANCE     Instances[HS_MAX_INSTANCES];
    ULONG           InstanceCount;
    UCHAR           Assembly[HS_MAX_PAYLOAD];
    ULONG           Assembled;
    ULONG           ExpectedTotal;
    ULONG           Timeouts;
    BOOLEAN         ProtocolReady;
    EX_RUNDOWN_REF  Rundown;
} HS_STATE, *PHS_STATE;

static HS_STATE g_Hs;

/* ------------------------------------------------------------------ */
/* Instances                                                         */
/* ------------------------------------------------------------------ */

/*
 * One control device per instance, which is why the device name carries a number. A single global device would work
 * for a class extension with one client; a digitizer plus a touchpad on the same platform needs two.
 * GAP: the class-extension registration and the child device creation.
 */
static NTSTATUS
HsAddInstance(_Inout_ PHS_STATE State, _In_ ULONG MaxPowerOnTimeMs, _Out_ PULONG InstanceId)
{
    KIRQL irql;
    PHS_INSTANCE instance;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->InstanceCount >= HS_MAX_INSTANCES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    instance = &State->Instances[State->InstanceCount++];
    RtlZeroMemory(instance, sizeof(*instance));
    instance->InstanceId = State->InstanceCount;
    instance->ControlDeviceNumber = State->InstanceCount - 1;
    instance->Power = HsPowerD0;
    instance->MaxPowerOnTimeMs = MaxPowerOnTimeMs;
    instance->UseD3Hot = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *InstanceId = instance->InstanceId;
    (VOID)g_DeviceNameFormat;
    (VOID)g_DeviceDescription;
    (VOID)g_ValueD3Hot;
    (VOID)g_ValueMaxPowerOn;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Protocol                                                          */
/* ------------------------------------------------------------------ */

/*
 * SPI delivers a byte stream with no acknowledgement, so the protocol must carry its own framing and its own integrity
 * check. A segment that fails its check is discarded and the whole report is lost - retrying at this layer is the only
 * option, because the bus cannot report an error.
 * GAP: the real HIDSPI header layout and the checksum algorithm.
 */
static NTSTATUS
HsReceiveSegment(_Inout_ PHS_STATE State, _In_ ULONG InstanceId, _In_ UCHAR SegmentId,
                 _In_ BOOLEAN LastSegment, _In_reads_(Length) const UCHAR *Data, _In_ ULONG Length)
{
    ULONG i;

    if (Data == NULL || Length == 0 || Length > HS_MAX_SEGMENT) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!State->ProtocolReady) {
        return STATUS_UNSUCCESSFUL;
    }

    /* GAP: the checksum. Everything below is the framing skeleton. */
    if (SegmentId == 0xFF) {
        for (i = 0; i < State->InstanceCount; i++) {
            if (State->Instances[i].InstanceId == InstanceId) {
                State->Instances[i].ChecksumErrors++;
                break;
            }
        }
        return STATUS_DEVICE_DATA_ERROR;    /* do not hand up a corrupt report */
    }

    if (State->Assembled + Length > HS_MAX_PAYLOAD) {
        State->Assembled = 0;               /* oversize: drop the assembly, start over */
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(State->Assembly + State->Assembled, Data, Length);
    State->Assembled += Length;

    for (i = 0; i < State->InstanceCount; i++) {
        if (State->Instances[i].InstanceId == InstanceId) {
            State->Instances[i].SegmentsReassembled++;
            if (LastSegment) {
                State->Instances[i].ReportsReceived++;
                State->Assembled = 0;       /* one complete report delivered */
            }
            break;
        }
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power                                                             */
/* ------------------------------------------------------------------ */

/*
 * D3hot is the trade: the device is not running, but the bus can still wake it, at a cost of ten to twenty
 * milliseconds. MaxPowerOnTime decides how long it stays up before paying that. Too short and a typing user feels the
 * wake on every key; too long and the battery pays instead.
 */
static NTSTATUS
HsEnterLowPower(_Inout_ PHS_STATE State, _In_ ULONG InstanceId)
{
    ULONG i;

    for (i = 0; i < State->InstanceCount; i++) {
        PHS_INSTANCE instance = &State->Instances[i];

        if (instance->InstanceId != InstanceId) {
            continue;
        }
        if (!instance->UseD3Hot) {
            return STATUS_UNSUCCESSFUL;     /* policy says stay on */
        }
        if (instance->InterruptPending) {
            return STATUS_UNSUCCESSFUL;     /* a report is waiting: do not sleep yet */
        }
        instance->Power = HsPowerD3Hot;
        instance->StayedOnMs = 0;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
HsWake(_Inout_ PHS_STATE State, _In_ ULONG InstanceId)
{
    ULONG i;

    for (i = 0; i < State->InstanceCount; i++) {
        PHS_INSTANCE instance = &State->Instances[i];

        if (instance->InstanceId != InstanceId) {
            continue;
        }
        if (instance->Power == HsPowerD3Hot) {
            instance->WakeCount++;
        }
        instance->Power = HsPowerD0;
        instance->InterruptPending = FALSE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * The timeout bookkeeping: once the device has been on longer than MaxPowerOnTime it is time to sleep, unless something
 * is pending.
 */
static VOID
HsTick(_Inout_ PHS_STATE State, _In_ ULONG ElapsedMs)
{
    ULONG i;

    for (i = 0; i < State->InstanceCount; i++) {
        PHS_INSTANCE instance = &State->Instances[i];

        if (instance->Power != HsPowerD0) {
            continue;
        }
        instance->StayedOnMs += ElapsedMs;
        if (instance->MaxPowerOnTimeMs != 0 &&
            instance->StayedOnMs >= instance->MaxPowerOnTimeMs) {
            (VOID)HsEnterLowPower(State, instance->InstanceId);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG instanceId = 0;
    UCHAR segment[8];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hs, sizeof(g_Hs));
    KeInitializeSpinLock(&g_Hs.Lock);
    ExInitializeRundownProtection(&g_Hs.Rundown);
    g_Hs.ProtocolReady = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KEYBOARD,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hs.Self = deviceObject;

    /* A touch digitizer with a 100 ms power-on budget: two segments forming one report. */
    (VOID)HsAddInstance(&g_Hs, 100, &instanceId);

    RtlZeroMemory(segment, sizeof(segment));
    (VOID)HsReceiveSegment(&g_Hs, instanceId, 0, FALSE, segment, sizeof(segment));
    (VOID)HsReceiveSegment(&g_Hs, instanceId, 1, TRUE, segment, sizeof(segment));
    HsTick(&g_Hs, 50);
    (VOID)HsWake(&g_Hs, instanceId);

    /* The KMDF class-extension registration and the HIDCLASS interface are GAPs: wdf.h, hidspi.h and hidclass.h are not
     * in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HsPassThrough;
    return STATUS_SUCCESS;
}
/*
 * circlass.c — Clean-room C reimplementation of Microsoft's circlass.sys
 *               ("Consumer IR Class Driver for eHome", 88 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Consumer IR Class Driver for eHome"; two DLLs - ntoskrnl and WDFLDR.
 *    Strings: CIRCLASS\IrDeviceV2, \Decoders, DecoderType, BitOrder, PortCount, PortReferenceString.
 * 2. It is the CLASS driver for Consumer IR and it sits BELOW the HID view of the same hardware. hidir
 *    (round 206) decodes a remote's codes and reports HID usages; circlass hands the RAW pulse sequence -
 *    mark and space durations - to user mode and lets it decide what the code means. "eHome" is the
 *    Windows Media Center remote receiver hardware.
 * 3. BitOrder is the string that shows why decoder configuration matters: infrared protocols differ in
 *    bit order, NEC being MSB-first and RC-5 LSB-first, and getting it backwards turns volume-up into
 *    power. PortCount and PortReferenceString cover the transmit side, because an eHome receiver has
 *    BLASTERS: one detector for receiving but several independently addressable LEDs for controlling a
 *    TV, a set-top box and an amplifier.
 * 4. Keeping the decoder in user mode is the right call and this driver's shape proves it: protocols
 *    differ in carrier, encoding, bit order and repeat behaviour, and users want to TEACH a remote new
 *    codes. Decoding in the kernel would mean a driver change and a new signature for every protocol;
 *    in user mode it is a configuration update. So circlass moves pulses, and hidir supplies semantics -
 *    two abstractions of one device, chosen by the consumer.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The pulse data format.
 *  - Transmit timing control.
 *  - The decoder registry structure.
 *  - Port addressing.
 *  - The interface to Media Center services.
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

#define CC_POOL_TAG 0x72636363u   /* 'cccr' */
#define CC_MAX_PORTS 4
#define CC_MAX_PULSES 64

/* Observed strings. */
static const WCHAR g_HardwareId[] = L"CIRCLASS\\IrDeviceV2";
static const WCHAR g_DecodersKey[] = L"\\Decoders";
static const WCHAR g_ValueDecoderType[] = L"DecoderType";
static const WCHAR g_ValueBitOrder[] = L"BitOrder";
static const WCHAR g_ValuePortCount[] = L"PortCount";
static const WCHAR g_ValuePortReference[] = L"PortReferenceString";

/* Infrared bit order: getting this backwards decodes volume-up as power. */
typedef enum _CC_BIT_ORDER {
    CcMsbFirst = 0,             /* NEC */
    CcLsbFirst                  /* RC-5 */
} CC_BIT_ORDER;

/* What a port can do. Receiving needs one detector; transmitting needs independently addressed LEDs. */
typedef enum _CC_PORT_KIND {
    CcPortReceive = 0,
    CcPortTransmit
} CC_PORT_KIND;

typedef struct _CC_PORT {
    ULONG       PortIndex;
    CC_PORT_KIND Kind;
    ULONG       DecoderType;
    CC_BIT_ORDER BitOrder;
    ULONG       PulsesCaptured;
    ULONG       PulsesSent;
    BOOLEAN     Open;
} CC_PORT, *PCC_PORT;

/* A raw pulse: a carrier burst or a gap, in microseconds. */
typedef struct _CC_PULSE {
    ULONG   DurationUs;
    BOOLEAN IsCarrier;
} CC_PULSE, *PCC_PULSE;

typedef struct _CC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    CC_PORT         Ports[CC_MAX_PORTS];
    ULONG           PortCount;
    CC_PULSE        CaptureBuffer[CC_MAX_PULSES];
    ULONG           CapturedCount;
    ULONG           Transmits;
    ULONG           Rejected;
    EX_RUNDOWN_REF  Rundown;
} CC_STATE, *PCC_STATE;

static CC_STATE g_Cc;

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

/*
 * Configuration comes from the registry because the decoder is user-chosen: a learning remote can add a
 * protocol without a driver change.
 * GAP: the decoder registry parse.
 */
static NTSTATUS
CcAddPort(_Inout_ PCC_STATE State, _In_ ULONG PortIndex, _In_ CC_PORT_KIND Kind,
          _In_ ULONG DecoderType, _In_ CC_BIT_ORDER BitOrder)
{
    KIRQL irql;
    PCC_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= CC_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = PortIndex;
    port->Kind = Kind;
    port->DecoderType = DecoderType;
    port->BitOrder = BitOrder;
    port->Open = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_HardwareId;
    (VOID)g_DecodersKey;
    (VOID)g_ValueDecoderType;
    (VOID)g_ValueBitOrder;
    (VOID)g_ValuePortCount;
    (VOID)g_ValuePortReference;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Capture                                                           */
/* ------------------------------------------------------------------ */

/*
 * Capturing just records durations; interpreting them is user mode's job, which is what makes a learning
 * remote possible without touching this driver.
 */
static NTSTATUS
CcCapture(_Inout_ PCC_STATE State, _In_ ULONG PortIndex, _In_ const CC_PULSE *Pulses,
          _In_ ULONG PulseCount)
{
    PCC_PORT port = NULL;
    ULONG i;
    KIRQL irql;

    if (Pulses == NULL || PulseCount == 0 || PulseCount > CC_MAX_PULSES) {
        State->Rejected++;
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex == PortIndex &&
            State->Ports[i].Kind == CcPortReceive) {
            port = &State->Ports[i];
            break;
        }
    }
    if (port == NULL) {
        State->Rejected++;
        return STATUS_UNSUCCESSFUL;     /* no receive port with that index */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    RtlCopyMemory(State->CaptureBuffer, Pulses, PulseCount * sizeof(CC_PULSE));
    State->CapturedCount = PulseCount;
    port->PulsesCaptured += PulseCount;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Transmit                                                          */
/* ------------------------------------------------------------------ */

/*
 * Transmit goes out of a blaster port and requires the port to be a transmitter - sending on a receive
 * port would silently do nothing, which is worse than failing.
 * GAP: the carrier modulation and the timing tolerances.
 */
static NTSTATUS
CcTransmit(_Inout_ PCC_STATE State, _In_ ULONG PortIndex, _In_ const CC_PULSE *Pulses,
           _In_ ULONG PulseCount)
{
    ULONG i;

    if (Pulses == NULL || PulseCount == 0 || PulseCount > CC_MAX_PULSES) {
        State->Rejected++;
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->PortCount; i++) {
        PCC_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        if (port->Kind != CcPortTransmit) {
            State->Rejected++;
            return STATUS_UNSUCCESSFUL;    /* a receive port cannot transmit */
        }
        /* GAP: modulate the pulses onto the LED at the protocol's carrier frequency. */
        port->PulsesSent += PulseCount;
        State->Transmits++;
        return STATUS_SUCCESS;
    }
    State->Rejected++;
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    CC_PULSE pulses[4];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Cc, sizeof(g_Cc));
    KeInitializeSpinLock(&g_Cc.Lock);
    ExInitializeRundownProtection(&g_Cc.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cc.Self = deviceObject;

    /* One NEC receiver (MSB-first) and two blasters, as an eHome box would have. */
    (VOID)CcAddPort(&g_Cc, 0, CcPortReceive, 0, CcMsbFirst);
    (VOID)CcAddPort(&g_Cc, 1, CcPortTransmit, 0, CcMsbFirst);
    (VOID)CcAddPort(&g_Cc, 2, CcPortTransmit, 1, CcLsbFirst);

    RtlZeroMemory(pulses, sizeof(pulses));
    pulses[0].DurationUs = 9000;
    pulses[0].IsCarrier = TRUE;
    pulses[1].DurationUs = 4500;
    pulses[1].IsCarrier = FALSE;
    (VOID)CcCapture(&g_Cc, 0, pulses, 2);           /* receive: fine */
    (VOID)CcTransmit(&g_Cc, 1, pulses, 2);          /* blaster: fine */
    (VOID)CcTransmit(&g_Cc, 0, pulses, 2);          /* receive port: refused */

    /* The KMDF registration and the pulse I/O interfaces are GAPs: wdf.h and the CIR structures are not in
     * this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CcPassThrough;
    return STATUS_SUCCESS;
}
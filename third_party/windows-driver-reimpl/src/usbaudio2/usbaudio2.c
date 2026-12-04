/*
 * usbaudio2.c — Clean-room C reimplementation of Microsoft's usbaudio2.sys
 *                 ("Microsoft USB Audio Class 2.0 Driver", 400 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft USB Audio Class 2.0 Driver"; five DLLs - ntoskrnl, HAL, WppRecorder, portcls and WDFLDR. Strings include five jack-description
 *    attributes and a minimum packet period override.
 * 2. The comparison with usbaudio is the point: 1.0 links ks.sys directly, 2.0 links portcls. Version 2.0 introduced clock domains - a device may have several independent clocks
 *    at different rates - and portcls's stream objects understand multi-clock formats while ks.sys leaves that to the driver. Upgrading the protocol means a heavier framework,
 *    the opposite of why 1.0 needs so little.
 * 3. The T%u_J%u_* strings are the five standard jack attributes - general location, geometric location, colour, port connection and connector type - which is HD Audio's jack
 *    model carried across to USB. Windows' audio panel draws a socket with a colour and a position, so a USB device must describe itself the same way the on-board codec does:
 *    one description model covering several buses, as HID reports cover USB, Bluetooth, I2C and SPI.
 * 4. MinPacketPeriodOverride and BufferConstraintsSettings exist because 2.0 allows variable packet periods and much higher bandwidth, up to many channels at high sample
 *    rates, so a single transfer can carry far more data and buffer management gets correspondingly harder. The wider the pipe, the more the buffering matters.
 * 5. Note where this sits in the spectrum of upgrades: SerCx to SerCx2 was a framework evolution, mrxsmb to mrxsmb20 was a complete rewrite, UDP to MsQuic was a protocol
 *    replacement - and this is framework replacement with the protocol preserved. Its size went up 35 percent for it.
 * 6. The five jack attributes each answer a UI question, and the panel users see cannot be drawn without all five: without a colour the socket is undefined, without a location
 *    it cannot be placed. That makes this the most user-facing of the project's hardware description formats, alongside EDID for displays and ACPI's _PLD for physical device
 *    location - all three existing so software knows what the hardware looks like.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The USB Audio 2.0 descriptors.
 *  - Clock domain implementation.
 *  - Variable packet period computation.
 *  - The jack mapping.
 *  - The portcls interface.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define U2_POOL_TAG 0x32736175u   /* 'uas2' */
#define U2_MAX_STREAMS 4
#define U2_MAX_CLOCKS 4
#define U2_MAX_JACKS 4

/* Observed strings: five attributes per jack, because the panel needs all five. */
static const WCHAR g_JackLocation[] = L"T%u_J%u_GenLocation";
static const WCHAR g_JackGeo[] = L"T%u_J%u_GeoLocation";
static const WCHAR g_JackColor[] = L"T%u_J%u_Color";
static const WCHAR g_JackConnection[] = L"T%u_J%u_PortConnection";
static const WCHAR g_JackConnector[] = L"T%u_J%u_ConnectorType";
static const WCHAR g_ValueMinPacketPeriod[] = L"MinPacketPeriodOverride";
static const WCHAR g_ValueBufferConstraints[] = L"BufferConstraintsSettings";
static const WCHAR g_WaveCategory[] = L"msft_wave";

/* What the audio panel needs in order to draw a socket. */
typedef struct _U2_JACK {
    ULONG       JackId;
    ULONG       TopologyId;
    ULONG       GeneralLocation;    /* front or rear panel */
    ULONG       GeometricLocation;  /* left, right, top, bottom */
    ULONG       Color;              /* green for output, pink for microphone */
    ULONG       PortConnection;     /* fixed or detachable */
    ULONG       ConnectorType;      /* 3.5mm, 6.35mm, RCA */
    BOOLEAN     Described;
} U2_JACK, *PU2_JACK;

/* 2.0 allows several independent clocks at different rates - the reason portcls is used. */
typedef struct _U2_CLOCK {
    ULONG       ClockId;
    ULONG       SampleRate;
    ULONG       Channels;
    ULONG       PacketPeriodSamples;
    BOOLEAN     Valid;
} U2_CLOCK, *PU2_CLOCK;

typedef struct _U2_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    U2_CLOCK        Clocks[U2_MAX_CLOCKS];
    ULONG           ClockCount;
    U2_JACK         Jacks[U2_MAX_JACKS];
    ULONG           JackCount;
    ULONG           Streams;
    ULONG           PeriodOverrides;
    ULONG           Underruns;
    ULONG           Overruns;
    ULONG           PartialJackDescriptions;   /* a socket the panel cannot draw */
    BOOLEAN         PortclsAttached;
    EX_RUNDOWN_REF  Rundown;
} U2_STATE, *PU2_STATE;

static U2_STATE g_U2;

/* ------------------------------------------------------------------ */
/* Clocks                                                            */
/* ------------------------------------------------------------------ */

/*
 * A 2.0 device may expose several clocks, so a stream must name one rather than assume the device has a single rate. That multiplicity is what brings portcls in, since ks.sys
 * alone would leave the driver implementing format negotiation and clock selection.
 * GAP: the clock descriptor parse and the portcls stream object.
 */
static NTSTATUS
U2AddClock(_Inout_ PU2_STATE State, _In_ ULONG SampleRate, _In_ ULONG Channels,
           _In_ ULONG PacketPeriodSamples, _Out_ PULONG ClockId)
{
    KIRQL irql;
    PU2_CLOCK clock;

    if (SampleRate == 0 || Channels == 0 || PacketPeriodSamples == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ClockCount >= U2_MAX_CLOCKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    clock = &State->Clocks[State->ClockCount++];
    RtlZeroMemory(clock, sizeof(*clock));
    clock->ClockId = State->ClockCount;
    clock->SampleRate = SampleRate;
    clock->Channels = Channels;
    clock->PacketPeriodSamples = PacketPeriodSamples;
    clock->Valid = TRUE;
    *ClockId = clock->ClockId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueBufferConstraints;
    (VOID)g_WaveCategory;
    return STATUS_SUCCESS;
}

/*
 * A packet period smaller than the device claims is the classic workaround, because some devices misreport it and then overrun.
 */
static NTSTATUS
U2OverridePacketPeriod(_Inout_ PU2_STATE State, _In_ ULONG ClockId, _In_ ULONG Samples)
{
    ULONG i;

    if (Samples == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->ClockCount; i++) {
        if (State->Clocks[i].ClockId != ClockId) {
            continue;
        }
        if (Samples > State->Clocks[i].PacketPeriodSamples) {
            return STATUS_INVALID_PARAMETER;    /* an override only shortens */
        }
        State->Clocks[i].PacketPeriodSamples = Samples;
        State->PeriodOverrides++;
        (VOID)g_ValueMinPacketPeriod;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Jacks                                                             */
/* ------------------------------------------------------------------ */

/*
 * All five attributes are required to describe a socket at all: HD Audio's model, carried to USB so the panel shows the same colours and positions for an external headset as
 * for the on-board codec.
 */
static NTSTATUS
U2DescribeJack(_Inout_ PU2_STATE State, _In_ ULONG GeneralLocation, _In_ ULONG GeoLocation,
               _In_ ULONG Color, _In_ ULONG PortConnection, _In_ ULONG ConnectorType,
               _Out_ PULONG JackId)
{
    KIRQL irql;
    PU2_JACK jack;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->JackCount >= U2_MAX_JACKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    jack = &State->Jacks[State->JackCount++];
    RtlZeroMemory(jack, sizeof(*jack));
    jack->JackId = State->JackCount;
    jack->TopologyId = 1;
    jack->GeneralLocation = GeneralLocation;
    jack->GeometricLocation = GeoLocation;
    jack->Color = Color;
    jack->PortConnection = PortConnection;
    jack->ConnectorType = ConnectorType;

    /* A socket is only drawable when every attribute is present. */
    if (GeneralLocation == 0 || Color == 0 || ConnectorType == 0) {
        State->PartialJackDescriptions++;
        jack->Described = FALSE;
    } else {
        jack->Described = TRUE;
    }
    *JackId = jack->JackId;

    (VOID)g_JackLocation;
    (VOID)g_JackGeo;
    (VOID)g_JackColor;
    (VOID)g_JackConnection;
    (VOID)g_JackConnector;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Streams                                                           */
/* ------------------------------------------------------------------ */

/*
 * The deadline is no longer a fixed millisecond: the period is whatever the clock declares, so the buffer constraints and the period together define the worst case. Higher
 * bandwidth makes that arithmetic matter more, not less.
 */
static NTSTATUS
U2OpenStream(_Inout_ PU2_STATE State, _In_ ULONG ClockId, _In_ ULONG ElapsedSamples,
             _In_ ULONG PeriodSamples)
{
    ULONG i;

    for (i = 0; i < State->ClockCount; i++) {
        PU2_CLOCK clock = &State->Clocks[i];

        if (clock->ClockId != ClockId) {
            continue;
        }
        if (!clock->Valid) {
            return STATUS_UNSUCCESSFUL;
        }
        if (ElapsedSamples > PeriodSamples) {
            /* The period passed without the buffer being serviced. */
            State->Underruns++;
            return STATUS_UNSUCCESSFUL;
        }
        State->Streams++;
        clock->Valid = TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * portcls is only usable if the framework is present; 2.0 needs it, so without it the device cannot be driven at all rather than degraded.
 */
static NTSTATUS
U2AttachPortcls(_Inout_ PU2_STATE State, _In_ BOOLEAN FrameworkPresent)
{
    if (!FrameworkPresent) {
        return STATUS_NOT_SUPPORTED;
    }
    State->PortclsAttached = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
U2PassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG clockId = 0;
    ULONG jackId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_U2, sizeof(g_U2));
    KeInitializeSpinLock(&g_U2.Lock);
    ExInitializeRundownProtection(&g_U2.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_SOUND,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_U2.Self = deviceObject;

    /* Two clocks - 48 kHz stereo and 192 kHz multi-channel - a fully described jack, a period override and a missed deadline. */
    (VOID)U2AddClock(&g_U2, 48000, 2, 48, &clockId);
    (VOID)U2AddClock(&g_U2, 192000, 8, 24, &clockId);
    (VOID)U2DescribeJack(&g_U2, 1, 2, 3, 1, 1, &jackId);
    (VOID)U2OverridePacketPeriod(&g_U2, 1, 32);
    (VOID)U2AttachPortcls(&g_U2, TRUE);
    (VOID)U2OpenStream(&g_U2, 1, 40, 32);     /* missed: the period is 32 samples */

    /* The 2.0 descriptors, the clock domains and the portcls stream object are GAPs: the USB audio headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = U2PassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = U2PassThrough;
    return STATUS_SUCCESS;
}
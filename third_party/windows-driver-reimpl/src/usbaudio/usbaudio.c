/*
 * usbaudio.c — Clean-room C reimplementation of Microsoft's usbaudio.sys
 *                ("USB Audio Class Driver", 296 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Audio Class Driver"; six DLLs - ntoskrnl, HAL, USBD, ks.sys, WMILIB and WppRecorder. Strings include CapturePacketsPerUrb and an idle-time
 *    setting.
 * 2. This is USB Audio 1.0, and usbaudio2 is the 2.0 counterpart - the third pair of coexisting generations in this project. They coexist because most headsets and microphones
 *    still implement 1.0: a protocol can be upgraded, hardware already sold cannot, so the host must stay backwards compatible while devices never move.
 * 3. Importing ks.sys makes this a Kernel Streaming client: it exposes USB audio endpoints as KS pins. HD Audio goes through portcls instead, which builds on KS, because portcls
 *    assumes a hardware DSP that HD Audio has and a USB headset does not. Hardware capability decides how deep the software stack goes.
 * 4. CapturePacketsPerUrb is the latency knob. USB audio uses isochronous transfer at one frame per millisecond, and how many packets go in each URB trades latency against
 *    interrupt load: eight packets means 8 ms of latency and few interrupts, one packet means 1 ms and many. A recorder wants low latency, playback can afford more.
 * 5. But USB audio's latency is not a buffer size - it is a DEADLINE. The device's buffer overruns or underruns if a frame is missed, and that is an audible click, so the driver
 *    has one millisecond to service each frame. That is hard real time on a system that is not real time, which is precisely why USB audio stutters when interrupt or DPC latency
 *    spikes. Four subsystems here carry deadlines and this is the tightest.
 * 6. ConservationIdleTime releases bandwidth when nothing is playing, which matters because a USB isochronous endpoint RESERVES bus bandwidth even while silent. Releasing it is
 *    recovering a bus-level scarce resource.
 * 7. Audio now has five paths in this project - HD Audio through portcls, USB Audio 1.0 here, USB Audio 2.0 still to do, Bluetooth through BthHFEnum and protected content
 *    through drmkaud - all converging on ks.sys or portcls. Several hardware paths, one software interface, as with storage media and network transports. What is special about
 *    audio is that the user hears the failure immediately, which is why its timing requirement is the strictest here.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The USB Audio 1.0 descriptors.
 *  - Isochronous endpoint management.
 *  - Clock synchronisation, the hardest part of USB audio.
 *  - The KS pin definitions.
 *  - The idle power-down flow.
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

#define UA_POOL_TAG 0x75617375u   /* 'usau' */
#define UA_MAX_STREAMS 4
#define UA_FRAME_US 1000          /* USB schedules an isochronous frame every millisecond */

/* Observed strings. */
static const WCHAR g_ValuePacketsPerUrb[] = L"CapturePacketsPerUrb";
static const WCHAR g_ValueIncludeFile[] = L"wdma_usb.inf";
static const WCHAR g_MediaCategories[] = L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\MediaCategories";
static const WCHAR g_ValuePowerSettings[] = L"PowerSettings";
static const WCHAR g_ValueConservationIdle[] = L"ConservationIdleTime";

/* Which direction a stream carries, and whether it can tolerate latency. */
typedef enum _UA_DIRECTION {
    UaCapture = 0,                  /* microphone: latency matters most */
    UaRender                        /* speakers: latency can be traded for fewer interrupts */
} UA_DIRECTION;

typedef struct _UA_STREAM {
    ULONG       StreamId;
    UA_DIRECTION Direction;
    ULONG       PacketsPerUrb;
    ULONG       Channels;
    ULONG       SampleRate;
    ULONG64     FramesDelivered;
    ULONG       Underruns;          /* the deadline was missed: an audible click */
    ULONG       Overruns;
    BOOLEAN     Active;
} UA_STREAM, *PUA_STREAM;

typedef struct _UA_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UA_STREAM       Streams[UA_MAX_STREAMS];
    ULONG           StreamCount;
    ULONG           IdleTimeoutMs;
    ULONG           BandwidthReserved;
    ULONG           BandwidthReleased;
    ULONG           PinCreated;
    ULONG           PowerTransitions;
    BOOLEAN         UsbAudio2Capable;   /* this driver speaks 1.0 only */
    EX_RUNDOWN_REF  Rundown;
} UA_STATE, *PUA_STATE;

static UA_STATE g_Ua;

/* ------------------------------------------------------------------ */
/* Streams                                                           */
/* ------------------------------------------------------------------ */

/*
 * Isochronous transfer carries one frame per millisecond with no retransmission, so the driver must service each frame on time. More packets per URB means fewer interrupts and
 * more latency; for capture the trade usually goes the other way. And because there is no retransmit, a missed deadline is not a slow read - it is a click the user hears.
 * GAP: the USB Audio 1.0 descriptors and the isochronous endpoint setup through USBD.
 */
static NTSTATUS
UaOpenStream(_Inout_ PUA_STATE State, _In_ UA_DIRECTION Direction, _In_ ULONG PacketsPerUrb,
             _In_ ULONG Channels, _In_ ULONG SampleRate, _Out_ PULONG StreamId)
{
    KIRQL irql;
    PUA_STREAM stream;

    if (PacketsPerUrb == 0 || Channels == 0 || SampleRate == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    /* More packets in a URB means more latency, so bounding it is bounding the worst case. */
    if (PacketsPerUrb > 16) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->StreamCount >= UA_MAX_STREAMS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    stream = &State->Streams[State->StreamCount++];
    RtlZeroMemory(stream, sizeof(*stream));
    stream->StreamId = State->StreamCount;
    stream->Direction = Direction;
    stream->PacketsPerUrb = PacketsPerUrb;
    stream->Channels = Channels;
    stream->SampleRate = SampleRate;
    stream->Active = TRUE;
    /* An isochronous endpoint reserves bus bandwidth whether or not it is used. */
    State->BandwidthReserved += Channels * (SampleRate / 1000) * 2;
    *StreamId = stream->StreamId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValuePacketsPerUrb;
    (VOID)g_ValueIncludeFile;
    (VOID)g_MediaCategories;
    return STATUS_SUCCESS;
}

/*
 * The deadline itself. One frame is one millisecond, so a delivery that takes two means a click - and there is no retransmission to hide it.
 */
static NTSTATUS
UaDeliverFrame(_Inout_ PUA_STATE State, _In_ ULONG StreamId, _In_ ULONG ElapsedMicroseconds)
{
    ULONG i;

    for (i = 0; i < State->StreamCount; i++) {
        PUA_STREAM stream = &State->Streams[i];

        if (stream->StreamId != StreamId || !stream->Active) {
            continue;
        }
        if (ElapsedMicroseconds > UA_FRAME_US) {
            /* Missed the frame: for capture the device buffer overran, for render it underran. */
            if (stream->Direction == UaCapture) {
                stream->Overruns++;
            } else {
                stream->Underruns++;
            }
            return STATUS_UNSUCCESSFUL;
        }
        stream->FramesDelivered++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Kernel Streaming                                                  */
/* ------------------------------------------------------------------ */

/*
 * The device's endpoints are presented as KS pins, which is how every audio path in Windows reaches user mode - except HD Audio, which goes through portcls because it has a DSP
 * to configure and a USB headset does not.
 */
static NTSTATUS
UaCreatePin(_Inout_ PUA_STATE State, _In_ ULONG StreamId)
{
    ULONG i;

    for (i = 0; i < State->StreamCount; i++) {
        if (State->Streams[i].StreamId != StreamId) {
            continue;
        }
        State->PinCreated++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Power                                                             */
/* ------------------------------------------------------------------ */

/*
 * An idle isochronous endpoint still reserves bus bandwidth, so going quiet has to release it - otherwise a silent headset costs the same as a playing one.
 */
static NTSTATUS
UaEnterIdle(_Inout_ PUA_STATE State, _In_ ULONG StreamId)
{
    ULONG i;

    for (i = 0; i < State->StreamCount; i++) {
        PUA_STREAM stream = &State->Streams[i];

        if (stream->StreamId != StreamId) {
            continue;
        }
        if (!stream->Active) {
            return STATUS_UNSUCCESSFUL;
        }
        stream->Active = FALSE;
        State->BandwidthReleased += stream->Channels * (stream->SampleRate / 1000) * 2;
        State->PowerTransitions++;
        (VOID)g_ValueConservationIdle;
        (VOID)g_ValuePowerSettings;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
UaSetRevision(_Inout_ PUA_STATE State, _In_ BOOLEAN Supports2)
{
    /* This driver speaks 1.0; a 2.0-only device needs the other driver. */
    State->UsbAudio2Capable = Supports2;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
UaPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG renderStream = 0;
    ULONG captureStream = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ua, sizeof(g_Ua));
    KeInitializeSpinLock(&g_Ua.Lock);
    ExInitializeRundownProtection(&g_Ua.Rundown);
    g_Ua.IdleTimeoutMs = 5000;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_SOUND,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ua.Self = deviceObject;

    /* A render stream with eight packets per URB (fewer interrupts, 8 ms latency) and a capture stream with one (1 ms latency), then idle releases bandwidth. */
    (VOID)UaOpenStream(&g_Ua, UaRender, 8, 2, 48000, &renderStream);
    (VOID)UaOpenStream(&g_Ua, UaCapture, 1, 1, 48000, &captureStream);
    (VOID)UaCreatePin(&g_Ua, renderStream);
    (VOID)UaDeliverFrame(&g_Ua, renderStream, 900);
    (VOID)UaDeliverFrame(&g_Ua, captureStream, 1500);   /* missed the 1 ms deadline */
    (VOID)UaEnterIdle(&g_Ua, renderStream);
    UaSetRevision(&g_Ua, FALSE);

    /* The descriptors, the isochronous endpoints and the KS pin factory are GAPs: the USB audio headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UaPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UaPassThrough;
    return STATUS_SUCCESS;
}
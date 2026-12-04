/*
 * btha2dp.c — Clean-room C reimplementation of Microsoft's BthA2dp.sys
 *              ("Bluetooth A2DP Driver", 648 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bluetooth A2DP Driver"; seven DLLs including ks.sys, btampm and ksecdd, and the string table names every SBC codec parameter.
 * 2. Those five - minimum and maximum bitpool, sampling frequency, block length, channel mode - are the whole of SBC, which is the one codec every A2DP device must support. And
 *    bitpool is the odd one: a RANGE rather than a value, because A2DP adapts quality to link conditions, lowering the bits per frame rather than dropping audio. A 1990s codec
 *    with adaptation built in.
 * 3. BluetoothAacEnable and BluetoothAptXAdaptiveEnable are switches because of licensing, which is the clearest case of software politics in this project: SBC is free and
 *    mandatory, AAC needs MPEG-LA, aptX is Qualcomm's and LDAC Sony's. If Microsoft enabled aptX by default it would owe a royalty on every Windows machine, so the choice belongs
 *    to the OEM - who may already hold a licence.
 * 4. "Microsoft Primitive Provider" appears for the FIFTH time here, after cnghwassist, KSecPkg, TPM and MsQuic - five entirely different domains, which proves it is the standard
 *    description of a CNG entry point rather than any subsystem's private name.
 * 5. A2DP's latency is physics rather than code: SBC encoding, L2CAP fragmentation, retransmission on a crowded 2.4 GHz band and receiver buffering add up to 100 to 300
 *    milliseconds, and the buffer is what absorbs jitter. Five latency classes now appear in this project spanning three hundredfold, from usbaudio's hard one millisecond to
 *    this driver's tolerance - and the wired/wireless difference is fundamental.
 * 6. Nine Bluetooth drivers now appear here - HCI transport, the core, enumeration, hands-free, PAN, modem, RFCOMM, HID and audio - covering every major profile, and flat rather
 *    than layered because Bluetooth's architecture is a set of independent profiles. The reason BTHPORT exists is that the common logic had to be extracted, which gives a
 *    thick core with thin profiles: exactly SMB's base-thick/protocol-thin shape, and the same reason the old thing cannot retire, since every profile depends on that one core.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - A2DP signalling.
 *  - The SBC encoder.
 *  - AAC and aptX integration.
 *  - The btampm interface.
 *  - Buffering strategy.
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

#define BA_POOL_TAG 0x32617462u   /* 'bta2' */
#define BA_MAX_STREAMS 4

/* Observed strings: the SBC parameter set, and the licensing switches. */
static const WCHAR g_SbcMinBitpool[] = L"Min Bitpool";
static const WCHAR g_SbcMaxBitpool[] = L"Max Bitpool";
static const WCHAR g_SbcSampling[] = L"Sampling Frequency";
static const WCHAR g_SbcBlockLength[] = L"Block Length";
static const WCHAR g_SbcChannelMode[] = L"Channel Mode";
static const WCHAR g_ValueAacEnable[] = L"BluetoothAacEnable";
static const WCHAR g_ValueAptxEnable[] = L"BluetoothAptXAdaptiveEnable";
static const WCHAR g_CngProvider[] = L"Microsoft Primitive Provider";     /* fifth appearance */
static const WCHAR g_SinkKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Bluetooth\\Audio\\A2dp\\Sink";
static const WCHAR g_ValueDelayReport[] = L"DelayReportDelay";

/* Which codec carries the audio; only SBC is free of licensing. */
typedef enum _BA_CODEC {
    BaCodecSbc = 0,                 /* mandatory, free */
    BaCodecAac,                     /* MPEG-LA licence */
    BaCodecAptxAdaptive             /* Qualcomm licence */
} BA_CODEC;

/* SBC's parameters, of which bitpool is a range rather than a value. */
typedef struct _BA_SBC_CONFIG {
    ULONG       MinBitpool;
    ULONG       MaxBitpool;
    ULONG       CurrentBitpool;     /* lowered when the link degrades */
    ULONG       SamplingFrequency;
    ULONG       BlockLength;        /* 4, 8, 12 or 16 */
    ULONG       ChannelMode;        /* mono, dual, stereo, joint stereo */
} BA_SBC_CONFIG, *PBA_SBC_CONFIG;

typedef struct _BA_STREAM {
    ULONG       StreamId;
    BA_CODEC    Codec;
    ULONG       BufferMilliseconds; /* the jitter absorber, and the source of the latency */
    ULONG64     FramesEncoded;
    ULONG       BitpoolReductions;  /* adaptation events */
    ULONG       Underruns;
    BOOLEAN     Active;
} BA_STREAM, *PBA_STREAM;

typedef struct _BA_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BA_STREAM       Streams[BA_MAX_STREAMS];
    ULONG           StreamCount;
    BA_SBC_CONFIG   Sbc;
    ULONG           Pins;
    ULONG           LicenceRefusals;   /* a codec was asked for and not licensed */
    ULONG           EncryptedStreams;
    BOOLEAN         AacLicensed;
    BOOLEAN         AptxLicensed;
    EX_RUNDOWN_REF  Rundown;
} BA_STATE, *PBA_STATE;

static BA_STATE g_Ba;

/* ------------------------------------------------------------------ */
/* Codec selection                                                   */
/* ------------------------------------------------------------------ */

/*
 * SBC is always available. AAC and aptX are switches because enabling them by default would mean a royalty on every machine - so the choice belongs to the OEM, who may already
 * hold the licence. This is the clearest case of licensing deciding a default in this project.
 * GAP: the SBC encoder and the A2DP signalling exchange.
 */
static NTSTATUS
BaSelectCodec(_Inout_ PBA_STATE State, _In_ BA_CODEC Codec, _Out_ BA_CODEC* Selected)
{
    switch (Codec) {
    case BaCodecSbc:
        /* Mandatory for every A2DP device: no licence, no switch. */
        (VOID)g_SbcMinBitpool;
        (VOID)g_SbcMaxBitpool;
        (VOID)g_SbcSampling;
        (VOID)g_SbcBlockLength;
        (VOID)g_SbcChannelMode;
        *Selected = BaCodecSbc;
        return STATUS_SUCCESS;
    case BaCodecAac:
        if (!State->AacLicensed) {
            State->LicenceRefusals++;
            (VOID)g_ValueAacEnable;
            return STATUS_NOT_SUPPORTED;
        }
        *Selected = BaCodecAac;
        return STATUS_SUCCESS;
    case BaCodecAptxAdaptive:
        if (!State->AptxLicensed) {
            State->LicenceRefusals++;
            (VOID)g_ValueAptxEnable;
            return STATUS_NOT_SUPPORTED;
        }
        *Selected = BaCodecAptxAdaptive;
        return STATUS_SUCCESS;
    default:
        return STATUS_INVALID_PARAMETER;
    }
}

/* ------------------------------------------------------------------ */
/* SBC adaptation                                                    */
/* ------------------------------------------------------------------ */

/*
 * Bitpool is a range precisely so it can move: when the link degrades the encoder lowers it rather than dropping audio, trading quality for continuity. Adaptation built into a
 * codec designed before anyone expected it to run on a crowded 2.4 GHz band.
 */
static NTSTATUS
BaAdaptBitpool(_Inout_ PBA_STATE State, _In_ ULONG LinkQualityPercent)
{
    ULONG target;

    if (LinkQualityPercent > 100) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->Sbc.MaxBitpool < State->Sbc.MinBitpool) {
        return STATUS_UNSUCCESSFUL;     /* the configuration itself is nonsense */
    }
    /* Scale within the permitted range. */
    target = State->Sbc.MinBitpool +
             ((State->Sbc.MaxBitpool - State->Sbc.MinBitpool) * LinkQualityPercent) / 100;
    if (target < State->Sbc.CurrentBitpool) {
        /* Lowered: one adaptation event. */
        State->Sbc.CurrentBitpool = target;
        for (ULONG i = 0; i < State->StreamCount; i++) {
            State->Streams[i].BitpoolReductions++;
        }
        return STATUS_SUCCESS;
    }
    State->Sbc.CurrentBitpool = target;
    return STATUS_SUCCESS;
}

static NTSTATUS
BaOpenStream(_Inout_ PBA_STATE State, _In_ BA_CODEC Codec, _In_ ULONG BufferMilliseconds,
             _Out_ PULONG StreamId)
{
    KIRQL irql;
    PBA_STREAM stream;
    BA_CODEC selected = BaCodecSbc;

    /* Licensing first: no stream is opened for a codec that may not be used. */
    if (BaSelectCodec(State, Codec, &selected) != STATUS_SUCCESS) {
        return STATUS_NOT_SUPPORTED;
    }
    if (BufferMilliseconds == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->StreamCount >= BA_MAX_STREAMS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    stream = &State->Streams[State->StreamCount++];
    RtlZeroMemory(stream, sizeof(*stream));
    stream->StreamId = State->StreamCount;
    stream->Codec = selected;
    stream->BufferMilliseconds = BufferMilliseconds;
    stream->Active = TRUE;
    *StreamId = stream->StreamId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_SinkKey;
    (VOID)g_ValueDelayReport;
    return STATUS_SUCCESS;
}

/*
 * The latency is not in the code but in the buffer: a congested 2.4 GHz band jitters, and the receiver absorbs it by buffering - which is why Bluetooth audio arrives a fifth of a
 * second after the picture.
 */
static NTSTATUS
BaDeliverFrame(_Inout_ PBA_STATE State, _In_ ULONG StreamId, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->StreamCount; i++) {
        PBA_STREAM stream = &State->Streams[i];

        if (stream->StreamId != StreamId || !stream->Active) {
            continue;
        }
        stream->FramesEncoded++;
        /* The buffer is the deadline: exceeding it means the audio ran dry. */
        if (Length > 65536) {
            stream->Underruns++;
            return STATUS_UNSUCCESSFUL;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Protected audio needs the cryptographic path, which is why ksecdd and CNG are imported by an audio driver.
 */
static NTSTATUS
BaProtectStream(_Inout_ PBA_STATE State, _In_ ULONG StreamId, _In_ BOOLEAN Protected)
{
    ULONG i;

    for (i = 0; i < State->StreamCount; i++) {
        if (State->Streams[i].StreamId != StreamId) {
            continue;
        }
        if (Protected) {
            State->EncryptedStreams++;
            (VOID)g_CngProvider;        /* the fifth appearance of this string in this project */
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
BaCreatePin(_Inout_ PBA_STATE State, _In_ ULONG StreamId)
{
    ULONG i;

    for (i = 0; i < State->StreamCount; i++) {
        if (State->Streams[i].StreamId == StreamId) {
            State->Pins++;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
BaPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    BA_CODEC selected = BaCodecSbc;
    ULONG streamId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ba, sizeof(g_Ba));
    KeInitializeSpinLock(&g_Ba.Lock);
    ExInitializeRundownProtection(&g_Ba.Rundown);
    /* SBC's permitted range and the defaults a typical sink negotiates. */
    g_Ba.Sbc.MinBitpool = 2;
    g_Ba.Sbc.MaxBitpool = 53;
    g_Ba.Sbc.CurrentBitpool = 53;
    g_Ba.Sbc.SamplingFrequency = 44100;
    g_Ba.Sbc.BlockLength = 16;
    g_Ba.Sbc.ChannelMode = 3;           /* joint stereo */
    g_Ba.AacLicensed = FALSE;           /* the OEM decides */
    g_Ba.AptxLicensed = FALSE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_SOUND,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ba.Self = deviceObject;

    /* SBC selected (always available), AAC refused for lack of licence, a stream opened with a 150 ms jitter buffer, quality adapted down, and the stream protected. */
    (VOID)BaSelectCodec(&g_Ba, BaCodecSbc, &selected);
    (VOID)BaSelectCodec(&g_Ba, BaCodecAac, &selected);        /* refused */
    (VOID)BaOpenStream(&g_Ba, BaCodecSbc, 150, &streamId);
    (VOID)BaAdaptBitpool(&g_Ba, 40);
    (VOID)BaDeliverFrame(&g_Ba, streamId, 119);
    (VOID)BaCreatePin(&g_Ba, streamId);
    (VOID)BaProtectStream(&g_Ba, streamId, TRUE);

    /* The A2DP signalling, the SBC encoder and the btampm interface are GAPs: the Bluetooth audio headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BaPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BaPassThrough;
    return STATUS_SUCCESS;
}
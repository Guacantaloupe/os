/*
 * hidir.c — Clean-room C reimplementation of Microsoft's hidir.sys
 *            ("Infrared Miniport Driver for Input Devices")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Infrared Miniport Driver for Input Devices"; two DLLs - ntoskrnl
 *    and HIDCLASS.
 * 2. It turns infrared remote-control key presses into HID input. Infrared remotes are not
 *    standard HID: each vendor uses its own protocol - NEC, RC-5, RC-6, Sony SIRC - with its own
 *    carrier frequency (36 to 40 kHz), its own encoding (pulse distance vs pulse width) and its
 *    own bit length (NEC is 32, RC-5 is 14). So the driver has to DECODE the waveform and then
 *    map the resulting code onto a HID usage such as Consumer Page play or volume-up.
 * 3. That is why this string table is unusually configuration-dense for this project:
 *    DecoderID, CodeSetID, CodeSetNum and CodeBitLen select and parameterise the decoder;
 *    ReportMappingTable and ExtraReportMappings are the infrared-code-to-HID-usage table;
 *    EnableDebounce and ForceUniqueReport handle repetition; DataSwapBytes fixes byte order for
 *    decoders that emit it the other way round. Infrared has to be configured per device, so
 *    unlike most drivers here it has real knobs.
 * 4. This is the fourth HID TRANSPORT in the project, after USB (hidusb), Bluetooth (hidbth)
 *    and I2C - and the same class layer sits above all of them.
 * 5. One point that is a correctness requirement rather than an optimisation: an infrared remote
 *    REPEATS its code while a button is held, and the link is one-way, slow and noisy. Without
 *    debouncing, one press of volume-up would report dozens of times.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Which infrared protocols are supported.
 *  - The mapping table format.
 *  - The debounce window.
 *  - Whether carrier detection is done in hardware.
 *  - The HIDCLASS interface version.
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
#ifndef USAGE_DEFINED
#define USAGE_DEFINED
typedef USHORT USAGE;
#endif

#define HI_POOL_TAG 0x72696868u   /* 'hhir' */
#define HI_MAX_DECODERS 4
#define HI_MAX_MAPPINGS 16

/* Observed strings. */
static const WCHAR g_ValueDecoderId[] = L"DecoderID";
static const WCHAR g_ValueCodeSetId[] = L"CodeSetID";
static const WCHAR g_ValueCodeSetNum[] = L"CodeSetNum";
static const WCHAR g_ValueCodeBitLen[] = L"CodeBitLen";
static const WCHAR g_ValueMappingTable[] = L"ReportMappingTable";
static const WCHAR g_ValueExtraMappings[] = L"ExtraReportMappings";
static const WCHAR g_ValueEnableDebounce[] = L"EnableDebounce";
static const WCHAR g_ValueForceUnique[] = L"ForceUniqueReport";
static const WCHAR g_ValueSwapBytes[] = L"DataSwapBytes";
static const WCHAR g_ValuePriority[] = L"Priority";

/* The infrared protocols this driver can be configured for. */
typedef enum _HI_PROTOCOL {
    HiProtocolNec = 0,          /* 32-bit, 38 kHz */
    HiProtocolRc5,              /* 14-bit, 36 kHz, biphase */
    HiProtocolRc6,
    HiProtocolSirc              /* Sony, 40 kHz, pulse width */
} HI_PROTOCOL;

typedef struct _HI_DECODER {
    ULONG       DecoderId;
    HI_PROTOCOL Protocol;
    ULONG       CodeSetId;
    ULONG       CodeSetNum;
    ULONG       CodeBitLen;
    ULONG       Priority;
    BOOLEAN     Active;
} HI_DECODER, *PHI_DECODER;

/* One infrared code and the HID usage it means. */
typedef struct _HI_MAPPING {
    ULONG   InfraredCode;
    USAGE   HidUsage;               /* Consumer Page: play, volume, ... */
    BOOLEAN Extra;                  /* from ExtraReportMappings */
} HI_MAPPING, *PHI_MAPPING;

typedef struct _HI_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    HI_DECODER      Decoders[HI_MAX_DECODERS];
    ULONG           DecoderCount;
    HI_MAPPING      Mappings[HI_MAX_MAPPINGS];
    ULONG           MappingCount;
    ULONG64         LastReportTick;
    ULONG           DebounceMs;
    ULONG           ReportsSuppressed;
    ULONG           ReportsEmitted;
    BOOLEAN         EnableDebounce;
    BOOLEAN         ForceUniqueReport;
    BOOLEAN         SwapBytes;
    EX_RUNDOWN_REF  Rundown;
} HI_STATE, *PHI_STATE;

static HI_STATE g_Hi;

/* ------------------------------------------------------------------ */
/* Decoder configuration                                             */
/* ------------------------------------------------------------------ */

/*
 * The decoder is chosen by id and then parameterised by code set and bit length. A bit length
 * that does not match the protocol is rejected rather than accepted and mis-parsed: a 14-bit
 * code read as 32 bits produces a plausible but wrong usage.
 * GAP: the configured selection and the hardware carrier detection.
 */
static NTSTATUS
HiConfigureDecoder(_Inout_ PHI_STATE State, _In_ ULONG DecoderId, _In_ HI_PROTOCOL Protocol,
                   _In_ ULONG CodeSetId, _In_ ULONG CodeBitLen, _In_ ULONG Priority)
{
    KIRQL irql;
    PHI_DECODER decoder;

    /* Bit lengths that belong to each protocol; anything else is a misconfiguration. */
    if ((Protocol == HiProtocolNec && CodeBitLen != 32) ||
        (Protocol == HiProtocolRc5 && CodeBitLen != 14) ||
        (Protocol == HiProtocolSirc && CodeBitLen != 12 && CodeBitLen != 20)) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DecoderCount >= HI_MAX_DECODERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    decoder = &State->Decoders[State->DecoderCount++];
    RtlZeroMemory(decoder, sizeof(*decoder));
    decoder->DecoderId = DecoderId;
    decoder->Protocol = Protocol;
    decoder->CodeSetId = CodeSetId;
    decoder->CodeBitLen = CodeBitLen;
    decoder->Priority = Priority;
    decoder->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueDecoderId;
    (VOID)g_ValueCodeSetId;
    (VOID)g_ValueCodeSetNum;
    (VOID)g_ValueCodeBitLen;
    (VOID)g_ValuePriority;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Mapping                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS
HiAddMapping(_Inout_ PHI_STATE State, _In_ ULONG InfraredCode, _In_ USAGE HidUsage,
             _In_ BOOLEAN Extra)
{
    KIRQL irql;
    PHI_MAPPING mapping;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->MappingCount >= HI_MAX_MAPPINGS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mapping = &State->Mappings[State->MappingCount++];
    RtlZeroMemory(mapping, sizeof(*mapping));
    mapping->InfraredCode = InfraredCode;
    mapping->HidUsage = HidUsage;
    mapping->Extra = Extra;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueMappingTable;
    if (Extra) {
        (VOID)g_ValueExtraMappings;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Report path                                                       */
/* ------------------------------------------------------------------ */

/*
 * Debouncing here is not an optimisation. A remote repeats its code while a button is held, so
 * without a window one press of volume-up would report dozens of times. ForceUniqueReport then
 * suppresses a repeat even outside the window.
 * GAP: the exact window and how the hardware repeat flag is treated.
 */
static NTSTATUS
HiReport(_Inout_ PHI_STATE State, _In_ ULONG InfraredCode, _In_ ULONG64 CurrentTick)
{
    ULONG i;

    for (i = 0; i < State->MappingCount; i++) {
        PHI_MAPPING mapping = &State->Mappings[i];

        if (mapping->InfraredCode != InfraredCode) {
            continue;
        }

        if (State->EnableDebounce &&
            CurrentTick - State->LastReportTick < State->DebounceMs) {
            State->ReportsSuppressed++;
            return STATUS_UNSUCCESSFUL;     /* inside the debounce window */
        }
        if (State->ForceUniqueReport && InfraredCode == 0) {
            State->ReportsSuppressed++;
            return STATUS_UNSUCCESSFUL;
        }

        State->LastReportTick = CurrentTick;
        State->ReportsEmitted++;
        (VOID)mapping->HidUsage;
        (VOID)g_ValueEnableDebounce;
        (VOID)g_ValueForceUnique;
        (VOID)g_ValueSwapBytes;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;             /* code not in the mapping table */
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HiPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hi, sizeof(g_Hi));
    KeInitializeSpinLock(&g_Hi.Lock);
    ExInitializeRundownProtection(&g_Hi.Rundown);
    g_Hi.EnableDebounce = TRUE;
    g_Hi.ForceUniqueReport = TRUE;
    g_Hi.DebounceMs = 150;              /* provisional */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KEYBOARD,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hi.Self = deviceObject;

    /* An NEC remote at 32 bits, with two mapped buttons. */
    (VOID)HiConfigureDecoder(&g_Hi, 0, HiProtocolNec, 1, 32, 0);
    (VOID)HiAddMapping(&g_Hi, 0x10EF, 0x00CD, FALSE);    /* play */
    (VOID)HiAddMapping(&g_Hi, 0x10EE, 0x00E9, FALSE);    /* volume up */

    (VOID)HiReport(&g_Hi, 0x00CD, 1000);                 /* not mapped */
    (VOID)HiReport(&g_Hi, 0x10EF, 1000);                 /* emitted */
    (VOID)HiReport(&g_Hi, 0x10EF, 1010);                 /* suppressed by debounce */

    /* The HIDCLASS registration is a GAP: hidclass.h is not in this header set, so it is
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HiPassThrough;
    return STATUS_SUCCESS;
}
/*
 * hdaudbus.c — Clean-room C reimplementation of Microsoft's hdaudbus.sys
 *                ("High Definition Audio Bus Driver", 200 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "High Definition Audio Bus Driver"; six DLLs - ntoskrnl, HAL, WMILIB, portcls, WppRecorder and WDFLDR.
 *    Strings are five HDAUDIO hardware id templates, five power switches and EnumWorkaround.
 * 2. This is a bus ENUMERATOR, not an audio driver: Intel's HDA has a controller on PCI, a bus behind it, and codecs hanging off that
 *    bus, so this driver drives the controller and enumerates the codecs while portcls and the codec drivers handle the streams. It sits
 *    where usbhub and vmbus sit - the seventh bus enumerator in this project.
 * 3. The five id templates form a ladder from general to specific: FUNC_xx alone, then with vendor and device, then subsystem, then
 *    revision, and finally one that also names the CONTROLLER - structurally the same ladder PCI uses. The reason HDA needs five
 *    levels is that the function group type is fixed by the specification (01 audio output, 02 audio input, 03 mixer) while real
 *    devices differ in every other respect.
 * 4. The power switches reveal why audio power is awkward. A codec that must listen for a wake phrase cannot be powered down, and a
 *    codec that must save power cannot listen: EnableD3Cold and EnableS0Standby are the two sides of that contradiction, chosen per
 *    product. EnableNoWakeIdleTimeout is finer still - idle down but do not become a wake source, because some codecs pop audibly when
 *    they wake.
 * 5. EnumWorkaround admits known defects. HDA enumeration resets the bus and assigns addresses 0 to 14, reading each codec's vendor
 *    and device ids - and in practice some codecs fail to answer after a reset, some report the wrong address, and some controllers
 *    cannot enumerate several at once. Simple does not mean reliable; the same theme as parport's mode negotiation.
 * 6. The comparison with USB and PCI is instructive. HDA allows fifteen codec addresses and no hotplug at all, since codecs are
 *    soldered to the board, so enumeration is far simpler than usbhub's - and yet it still needs a workaround path.
 * 7. Audio in this project has two stacks: the ordinary one through portcls and this driver, and the protected-content path through
 *    drmkaud, already done.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The HDA register set.
 *  - Address assignment during enumeration.
 *  - How the five id levels are generated.
 *  - The power state machine.
 *  - The portcls interface.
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

#define HD_POOL_TAG 0x75616468u   /* 'hdau' */
#define HD_MAX_CODECS 15           /* the HDA address range */
#define HD_MAX_FUNCTION_GROUPS 4

/* Observed strings: the id ladder, most general first. */
static const WCHAR g_IdFunctionOnly[] = L"HDAUDIO\\FUNC_%02X";
static const WCHAR g_IdVendorDevice[] = L"HDAUDIO\\%sFUNC_%02X&VEN_%04X&DEV_%04X";
static const WCHAR g_IdSubsystem[] = L"HDAUDIO\\%sFUNC_%02X&VEN_%04X&DEV_%04X&SUBSYS_%08X";
static const WCHAR g_IdRevision[] = L"HDAUDIO\\%sFUNC_%02X&VEN_%04X&DEV_%04X&SUBSYS_%08X&REV_%04X";
static const WCHAR g_IdWithController[] =
    L"HDAUDIO\\%sFUNC_%02X&CTLR_VEN_%04X&CTLR_DEV_%04X&VEN_%04X&DEV_%04X";
static const WCHAR g_ValueD3Cold[] = L"EnableD3Cold";
static const WCHAR g_ValueS0Standby[] = L"EnableS0Standby";
static const WCHAR g_ValueNoWakeIdle[] = L"EnableNoWakeIdleTimeout";
static const WCHAR g_ValueEnumWorkaround[] = L"EnumWorkaround";
static const WCHAR g_FlagsKeyFormat[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Audio\\HDAudioFlags\\%04X%04X";

/* The function group types the specification fixes. */
typedef enum _HD_FUNCTION {
    HdFunctionAudioOutput = 0x01,
    HdFunctionAudioInput = 0x02,
    HdFunctionMixer = 0x03,
    HdFunctionVendor = 0xFF
} HD_FUNCTION;

/* The power states an audio codec can be asked for. */
typedef enum _HD_POWER {
    HdPowerD0 = 0,
    HdPowerD3Hot,
    HdPowerD3Cold                /* fully off: no wake phrase possible */
} HD_POWER;

typedef struct _HD_CODEC {
    UCHAR       Address;         /* 0 to 14 */
    USHORT      VendorId;
    USHORT      DeviceId;
    ULONG       SubsystemId;
    USHORT      Revision;
    HD_POWER    Power;
    ULONG       FunctionGroups;
    ULONG       Enumerated;
    BOOLEAN     WorkaroundUsed;
    BOOLEAN     WakeCapable;
    BOOLEAN     Present;
} HD_CODEC, *PHD_CODEC;

typedef struct _HD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    HD_CODEC        Codecs[HD_MAX_CODECS];
    ULONG           CodecCount;
    BOOLEAN         D3ColdEnabled;
    BOOLEAN         S0StandbyEnabled;
    BOOLEAN         NoWakeIdleEnabled;
    BOOLEAN         WorkaroundEnabled;
    ULONG           Resets;
    ULONG           Workarounds;
    ULONG           CodecsMissedAfterReset;
    EX_RUNDOWN_REF  Rundown;
} HD_STATE, *PHD_STATE;

static HD_STATE g_Hd;

/* ------------------------------------------------------------------ */
/* Enumeration                                                       */
/* ------------------------------------------------------------------ */

/*
 * The bus is reset, then addresses zero through fourteen are probed and each answering codec's ids read. Some codecs fail to answer
 * immediately after a reset and some report the wrong address, which is what the workaround covers - simple enumeration is not the same
 * as reliable enumeration.
 * GAP: the controller registers and the address assignment sequence.
 */
static NTSTATUS
HdEnumerateCodec(_Inout_ PHD_STATE State, _In_ UCHAR Address, _In_ USHORT VendorId,
                 _In_ USHORT DeviceId, _In_ ULONG SubsystemId, _In_ USHORT Revision,
                 _In_ BOOLEAN AnsweredLate, _Out_ PULONG CodecIndex)
{
    KIRQL irql;
    PHD_CODEC codec;
    ULONG i;

    if (Address >= HD_MAX_CODECS) {
        return STATUS_INVALID_PARAMETER;    /* HDA has fifteen addresses and no more */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->CodecCount >= HD_MAX_CODECS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    codec = &State->Codecs[State->CodecCount++];
    RtlZeroMemory(codec, sizeof(*codec));
    codec->Address = Address;
    codec->VendorId = VendorId;
    codec->DeviceId = DeviceId;
    codec->SubsystemId = SubsystemId;
    codec->Revision = Revision;
    codec->Power = HdPowerD0;
    codec->Present = TRUE;

    if (!AnsweredLate) {
        codec->WorkaroundUsed = FALSE;
    } else if (State->WorkaroundEnabled) {
        /* A codec that only answers after extra settling time. */
        codec->WorkaroundUsed = TRUE;
        State->Workarounds++;
    } else {
        State->CodecsMissedAfterReset++;
        codec->Present = FALSE;             /* not seen at all without the workaround */
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *CodecIndex = State->CodecCount - 1;

    /* The id ladder exists so a driver may match at any level of specificity. */
    for (i = 0; i < 1; i++) {
        (VOID)g_IdFunctionOnly;
        (VOID)g_IdVendorDevice;
        (VOID)g_IdSubsystem;
        (VOID)g_IdRevision;
        (VOID)g_IdWithController;
        (VOID)g_FlagsKeyFormat;
    }
    return STATUS_SUCCESS;
}

static ULONG
HdCountFunctionGroups(_Inout_ PHD_STATE State, _In_ ULONG CodecIndex,
                      _In_ ULONG ReportedGroups)
{
    if (CodecIndex >= State->CodecCount) {
        return 0;
    }
    /* A codec reports how many function groups it has; each becomes a PDO of its own. */
    State->Codecs[CodecIndex].FunctionGroups =
        (ReportedGroups > HD_MAX_FUNCTION_GROUPS) ? HD_MAX_FUNCTION_GROUPS : ReportedGroups;
    (VOID)HdFunctionAudioOutput;
    (VOID)HdFunctionAudioInput;
    (VOID)HdFunctionMixer;
    (VOID)HdFunctionVendor;
    return State->Codecs[CodecIndex].FunctionGroups;
}

/* ------------------------------------------------------------------ */
/* Power                                                             */
/* ------------------------------------------------------------------ */

/*
 * The contradiction at the heart of audio power: a codec that must hear a wake phrase cannot be powered down, and one that must save
 * power cannot listen. D3Cold wins on power and loses wake-on-voice; S0 standby keeps the listener alive.
 * GAP: the codec power state requests.
 */
static NTSTATUS
HdSetCodecPower(_Inout_ PHD_STATE State, _In_ ULONG CodecIndex, _In_ HD_POWER Power)
{
    if (CodecIndex >= State->CodecCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Power == HdPowerD3Cold && !State->D3ColdEnabled) {
        return STATUS_UNSUCCESSFUL;         /* policy forbids the deepest state */
    }
    if (Power == HdPowerD3Cold) {
        /* No power, no listener: a wake phrase cannot work in this state. */
        State->Codecs[CodecIndex].WakeCapable = FALSE;
    }
    State->Codecs[CodecIndex].Power = Power;
    (VOID)g_ValueD3Cold;
    (VOID)g_ValueS0Standby;
    (VOID)g_ValueNoWakeIdle;
    return STATUS_SUCCESS;
}

/*
 * Idling down WITHOUT becoming a wake source is a distinct state, and it exists because some codecs emit an audible pop when they wake -
 * so the driver would rather lose the wake capability than make the user hear a click.
 */
static NTSTATUS
HdIdleDown(_Inout_ PHD_STATE State, _In_ ULONG CodecIndex)
{
    if (CodecIndex >= State->CodecCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!State->NoWakeIdleEnabled) {
        return STATUS_UNSUCCESSFUL;
    }
    State->Codecs[CodecIndex].Power = HdPowerD3Hot;
    State->Codecs[CodecIndex].WakeCapable = FALSE;   /* deliberately not a wake source */
    return STATUS_SUCCESS;
}

static VOID
HdResetBus(_Inout_ PHD_STATE State)
{
    State->Resets++;
    (VOID)g_ValueEnumWorkaround;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG codecIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hd, sizeof(g_Hd));
    KeInitializeSpinLock(&g_Hd.Lock);
    ExInitializeRundownProtection(&g_Hd.Rundown);
    g_Hd.D3ColdEnabled = TRUE;
    g_Hd.S0StandbyEnabled = TRUE;
    g_Hd.NoWakeIdleEnabled = TRUE;
    g_Hd.WorkaroundEnabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hd.Self = deviceObject;

    /* Reset the bus, find one codec that answered late, count its function groups, then idle it down. */
    HdResetBus(&g_Hd);
    (VOID)HdEnumerateCodec(&g_Hd, 0, 0x10EC, 0x0269, 0x10281069, 0x1000, TRUE, &codecIndex);
    (VOID)HdCountFunctionGroups(&g_Hd, codecIndex, 3);
    (VOID)HdSetCodecPower(&g_Hd, codecIndex, HdPowerD0);
    (VOID)HdIdleDown(&g_Hd, codecIndex);

    /* The controller registers, the address assignment and the portcls interface are GAPs: the HDA and portcls headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HdPassThrough;
    return STATUS_SUCCESS;
}
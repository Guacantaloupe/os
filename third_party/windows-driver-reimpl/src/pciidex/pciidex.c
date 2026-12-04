/*
 * pciidex.c — Clean-room C reimplementation of Microsoft's pciidex.sys
 *              ("PCI IDE Bus Driver Extension")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "PCI IDE Bus Driver Extension"; two DLLs - ntoskrnl and
 *    HAL.
 * 2. This closes the ATA stack from the top. Three rounds now:
 *      pciidex  finds the channels, creates a device per channel, programs the
 *               timing registers
 *      ataport  the port and protocol layer: queueing, timeouts, choosing the
 *               timing mode
 *      atapi    the miniport: moves SCSI CDBs into ATA registers
 *    pciidex is the BUS driver extension: after pci.sys enumerates an IDE
 *    controller, pciidex finds its channels (normally primary and secondary),
 *    creates \Device\Ide\PciIde%dChannel%d for each, and publishes the hardware id
 *    PCIIDE\IDEChannel so ataport can bind to it.
 * 3. The strings carry two important ideas:
 *      ChannelStateMask and ChannelStateOffset - on some chipsets the channel status
 *          bits are NOT at the position the ATA spec says they are, so the offset
 *          comes from configuration rather than being hard-coded. That is a hardware
 *          quirk table in its purest form.
 *      TransferModeTiming - the per-mode period values. Note the division of labour
 *          this implies: ataport DECIDES which mode the device supports, pciidex
 *          WRITES it into the hardware.
 *    Internal_IDE_Channel marks the chipset's native channels as distinct from those
 *    on an add-in card.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The meaning of each channel status bit.
 *  - The timing register programming algorithm.
 *  - The reset sequence.
 *  - Multi-channel controller enumeration.
 *  - Interaction with PCI configuration space.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_NOT_READY
#define STATUS_DEVICE_NOT_READY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define PI_POOL_TAG 0x78736470u   /* 'pdsx' */
#define PI_MAX_CHANNELS 2          /* primary and secondary */

/* Observed strings. */
static const WCHAR g_ControllerFormat[] = L"\\Device\\Ide\\PciIde%d";
static const WCHAR g_ChannelFormat[] = L"\\Device\\Ide\\PciIde%dChannel%d";
static const WCHAR g_HardwareId[] = L"PCIIDE\\IDEChannel";
static const WCHAR g_ValueStateMask[] = L"ChannelStateMask";
static const WCHAR g_ValueStateOffset[] = L"ChannelStateOffset";
static const WCHAR g_ValueTransferTiming[] = L"TransferModeTiming";
static const WCHAR g_InternalChannel[] = L"Internal_IDE_Channel";

/* Timing periods in nanoseconds, indexed by mode: PIO 0-4 then UDMA 0-6. */
static const ULONG g_TimingPeriodsNs[] = { 600, 383, 240, 180, 120, 120, 80, 60, 60, 50, 40, 30 };

typedef struct _PI_CHANNEL {
    ULONG       ChannelIndex;
    ULONG       StateOffset;        /* from ChannelStateOffset - chipset quirk */
    ULONG       StateMask;          /* from ChannelStateMask */
    ULONG       LastState;
    BOOLEAN     Internal;
    BOOLEAN     Enabled;
    PDEVICE_OBJECT DeviceObject;
} PI_CHANNEL, *PPI_CHANNEL;

typedef struct _PI_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PI_CHANNEL      Channels[PI_MAX_CHANNELS];
    ULONG           ChannelCount;
    ULONG           ControllerIndex;
    ULONG           ResetsIssued;
    EX_RUNDOWN_REF  Rundown;
} PI_STATE, *PPI_STATE;

static PI_STATE g_Pi;

/* ------------------------------------------------------------------ */
/* Channel status                                                    */
/* ------------------------------------------------------------------ */

/*
 * The status bits are read at a CONFIGURED offset, because not every chipset puts
 * them where the specification says. This is why the same driver works across
 * controllers it has never seen.
 * GAP: which bit means what (active, error, interrupt pending...).
 */
static ULONG
PiReadChannelState(_In_ PPI_CHANNEL Channel, _In_ ULONG RawRegister)
{
    ULONG value;

    value = (RawRegister >> Channel->StateOffset) & Channel->StateMask;

    (VOID)g_ValueStateMask;
    (VOID)g_ValueStateOffset;
    return value;
}

/* ------------------------------------------------------------------ */
/* Timing programming                                                */
/* ------------------------------------------------------------------ */

/*
 * ataport chose the mode; this function writes the period for it. Programming the
 * wrong period does not fail loudly - it produces intermittent transfer errors,
 * which is why the table is data rather than arithmetic.
 * GAP: the register layout for the timing values.
 */
static ULONG
PiTimingForMode(_In_ ULONG ModeIndex)
{
    if (ModeIndex >= sizeof(g_TimingPeriodsNs) / sizeof(g_TimingPeriodsNs[0])) {
        return g_TimingPeriodsNs[0];
    }

    (VOID)g_ValueTransferTiming;
    return g_TimingPeriodsNs[ModeIndex];
}

static NTSTATUS
PiProgramTiming(_Inout_ PPI_STATE State, _Inout_ PPI_CHANNEL Channel, _In_ ULONG ModeIndex)
{
    ULONG period = PiTimingForMode(ModeIndex);

    if (!Channel->Enabled) {
        return STATUS_DEVICE_NOT_READY;
    }

    /* GAP: write `period` into the channel's timing register pair. */
    (VOID)period;
    (VOID)State;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Channel creation                                                  */
/* ------------------------------------------------------------------ */

/*
 * One device per channel, named PciIde<controller>Channel<index>, carrying the
 * hardware id that ataport binds to.
 */
static NTSTATUS
PiAddChannel(_Inout_ PPI_STATE State, _In_ ULONG ChannelIndex, _In_ ULONG StateOffset,
             _In_ ULONG StateMask, _In_ BOOLEAN Internal)
{
    KIRQL irql;
    PPI_CHANNEL channel;

    if (ChannelIndex >= PI_MAX_CHANNELS) {
        return STATUS_UNSUCCESSFUL;     /* an IDE controller has two channels */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    channel = &State->Channels[ChannelIndex];
    RtlZeroMemory(channel, sizeof(*channel));
    channel->ChannelIndex = ChannelIndex;
    channel->StateOffset = StateOffset;
    channel->StateMask = StateMask;
    channel->Internal = Internal;
    channel->Enabled = TRUE;
    if (State->ChannelCount <= ChannelIndex) {
        State->ChannelCount = ChannelIndex + 1;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ControllerFormat;
    (VOID)g_ChannelFormat;
    (VOID)g_HardwareId;
    if (Internal) {
        (VOID)g_InternalChannel;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
PiResetChannel(_Inout_ PPI_STATE State, _Inout_ PPI_CHANNEL Channel)
{
    /* GAP: the SRST sequence and the settle delay that follows it. */
    State->ResetsIssued++;
    Channel->LastState = 0;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PiPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Pi, sizeof(g_Pi));
    KeInitializeSpinLock(&g_Pi.Lock);
    ExInitializeRundownProtection(&g_Pi.Rundown);
    g_Pi.ControllerIndex = 0;

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_CONTROLLER, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pi.Self = deviceObject;

    /* Two native channels, status bits at the standard position (offset 0, mask 0xFF). */
    (VOID)PiAddChannel(&g_Pi, 0, 0, 0xFF, TRUE);
    (VOID)PiAddChannel(&g_Pi, 1, 0, 0xFF, TRUE);
    (VOID)PiProgramTiming(&g_Pi, &g_Pi.Channels[0], 4);   /* PIO 4 */
    (VOID)PiResetChannel(&g_Pi, &g_Pi.Channels[0]);
    (VOID)PiReadChannelState(&g_Pi.Channels[0], 0x50);

    /* pci.sys owns the PCI configuration space and hands this driver its resources;
     * that interface is recorded rather than stubbed, since it is not in this header
     * set. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PiPassThrough;
    return STATUS_SUCCESS;
}
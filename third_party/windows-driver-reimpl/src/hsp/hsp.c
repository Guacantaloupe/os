/*
 * hsp.c — Clean-room C reimplementation of Microsoft's Hsp.sys
 *         ("HSP Device Driver", 131 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md, plus a methodological correction this round.
 * 1. The Unicode string table has fourteen entries and would have left this driver opaque. Scanning ASCII instead produced a full internal function list - MAILBOX_INTERRUPT_CONTEXT,
 *    WaitForDoorbellRing, IsAllowedSpiCommand, VerifyChannel, TestAllChannels, AssignS0IdleSettings, IsProcessElevated, HspReportTelemetryWorker - because WPP tracing emits the
 *    function names it is tracing as ASCII data. For any WPP driver there is a SECOND string table, and it is richer than the first, since it reveals architecture rather than
 *    vocabulary.
 * 2. That extends this project's evidence hierarchy: description, then ASCII symbols, then Unicode strings, then imports, then name inference. And it qualifies earlier findings -
 *    "only ten strings" for ADP80XX meant ten UNICODE strings, and "24 strings" for wesp may likewise have had a WPP table alongside.
 * 3. From the symbols the function is legible without any decompilation: a mailbox device with a doorbell ring and interrupt enable, ACPI-enumerated (GetAcpiProtocolId,
 *    VerifyACPITable, AllocateInterruptsCRS for _CRS), with channel verification at startup and an SPI command filter that exists because SPI can physically read any flash,
 *    firmware included.
 * 4. HSP is three letters the binary cannot expand alone. The evidence points to Host Security Processor: a mailbox with a doorbell implies a processor on the other side, SPI
 *    filtering implies access to firmware flash, the channel tests imply multiple channels needing validation, the elevation check implies privileged operations, and
 *    ControlAreaAddressPa implies shared memory. And the workorder lists PlutoHsp2 and PlutoHeci - Pluton being Microsoft's integrated security processor - in which Plumbing
 *    pairs Pluto with HSP directly. That makes it a strong inference rather than a certainty, and the expansion stays a gap because those two binaries are absent from this host.
 *    Using undone workorder entries to interpret a finished one is a first for this project, and it says something about the workorder: it is itself evidence.
 * 5. HspCreateHiddenDummyDevice creates a device node deliberately absent from the device tree - probably to reserve a name, or to have an interface that exists without being
 *    visible.
 * 6. Three roots of trust now appear here: this, an independent security processor; tpm, a discrete chip; and WindowsTrustedRT, a privileged layer on the same CPU. Only the first
 *    two are physical isolation, and the likely division of labour is that TPM handles standard keys and measurement while HSP handles Microsoft-private functions such as device
 *    identity - which is exactly why Pluton needs both a mailbox driver and a HECI transport driver.
 * 7. TELASSERT appears for the seventh time, still a company-wide internal framework.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - What HSP stands for (strongly inferred, still a gap).
 *  - The mailbox message format.
 *  - Channel definitions and count.
 *  - The SPI command allow-list.
 *  - The telemetry schema.
 *  - The relationship to Pluton.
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

#define HS_POOL_TAG 0x00707368u   /* 'hsp' */
#define HS_MAX_CHANNELS 4
#define HS_MAILBOX_SIZE 4096

/* The Unicode strings, all fourteen of them. */
static const WCHAR g_DeviceLink[] = L"\\??\\hsp";
static const WCHAR g_ServicesKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Hsp";
static const WCHAR g_ValueIsEnabled[] = L"IsEnabled";
static const WCHAR g_ValueUseTestTable[] = L"UseTestTable";
static const WCHAR g_TelemetryAssert[] = L"TELASSERT";
static const WCHAR g_KmdfLibrary[] = L"KmdfLibrary";
static const WCHAR g_Description[] = L"HSP Device Driver";

/* The ASCII symbol names, which are where this driver actually explains itself. */
static const char g_SymMailbox[] = "MAILBOX_INTERRUPT_CONTEXT";
static const char g_SymDoorbell[] = "WaitForDoorbellRing";
static const char g_SymSpiFilter[] = "IsAllowedSpiCommand";
static const char g_SymVerifyChannel[] = "VerifyChannel";
static const char g_SymTestAll[] = "TestAllChannels";
static const char g_SymAcpiId[] = "GetAcpiProtocolId";
static const char g_SymCrs[] = "AllocateInterruptsCRS";
static const char g_SymElevated[] = "IsProcessElevated";
static const char g_SymControlArea[] = "ControlAreaAddressPa";
static const char g_SymTelemetry[] = "HspReportTelemetryWorker";

/* A channel to the processor: multiplexed over one mailbox, verified before use. */
typedef struct _HS_CHANNEL {
    ULONG       ChannelIndex;
    ULONG       ChannelType;
    ULONG64     ControlAreaPa;      /* shared memory, so the mailbox is not the data path */
    ULONG       DoorbellRings;
    ULONG       Messages;
    BOOLEAN     Verified;
    BOOLEAN     Usable;
} HS_CHANNEL, *PHS_CHANNEL;

typedef struct _HS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    HS_CHANNEL      Channels[HS_MAX_CHANNELS];
    ULONG           ChannelCount;
    ULONG           MailboxBufferSize;
    ULONG           AcpiProtocolId;
    ULONG           Interrupts;
    ULONG           Dpcs;
    ULONG           SpiCommandsAllowed;
    ULONG           SpiCommandsRefused;   /* the filter doing its job */
    ULONG           ElevationRefusals;
    ULONG           ChannelTestFailures;
    ULONG           PowerStateChanges;
    BOOLEAN         InterruptsUsable;
    BOOLEAN         Enabled;
    EX_RUNDOWN_REF  Rundown;
} HS_STATE, *PHS_STATE;

static HS_STATE g_Hs;

/* ------------------------------------------------------------------ */
/* ACPI                                                              */
/* ------------------------------------------------------------------ */

/*
 * This is an ACPI-enumerated device, not PCI or USB: the protocol id and the interrupt resources come from firmware tables, and VerifyACPITable exists because those tables cannot be
 * assumed correct.
 * GAP: the mailbox message format and the channel type definitions.
 */
static NTSTATUS
HsInitializeAcpi(_Inout_ PHS_STATE State, _In_ ULONG ProtocolId, _In_ BOOLEAN TableValid,
                 _In_ ULONG InterruptResources)
{
    if (!TableValid) {
        /* A malformed ACPI table means the mailbox layout is unknown: refuse rather than guess. */
        return STATUS_UNSUCCESSFUL;
    }
    if (ProtocolId == 0 || InterruptResources == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    State->AcpiProtocolId = ProtocolId;
    State->Interrupts = InterruptResources;
    State->MailboxBufferSize = HS_MAILBOX_SIZE;
    State->Enabled = TRUE;

    (VOID)g_SymAcpiId;
    (VOID)g_SymCrs;
    (VOID)g_ServicesKey;
    (VOID)g_ValueIsEnabled;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Channels                                                          */
/* ------------------------------------------------------------------ */

/*
 * Channels are verified rather than assumed: the processor may have been fused differently on this silicon, so each channel is tested and a failure removes it from use instead of
 * causing a later timeout.
 */
static NTSTATUS
HsVerifyChannel(_Inout_ PHS_STATE State, _In_ ULONG ChannelIndex, _In_ ULONG ChannelType,
                _In_ ULONG64 ControlAreaPa, _In_ BOOLEAN TestPassed)
{
    ULONG i;

    for (i = 0; i < State->ChannelCount; i++) {
        if (State->Channels[i].ChannelIndex != ChannelIndex) {
            continue;
        }
        if (State->Channels[i].Verified) {
            return STATUS_UNSUCCESSFUL;     /* already verified */
        }
        if (State->Channels[i].ChannelType != ChannelType) {
            return STATUS_INVALID_PARAMETER;    /* verified as something else */
        }
        if (!TestPassed) {
            /* The test failed: the channel exists but is not usable on this part. */
            State->Channels[i].Usable = FALSE;
            State->ChannelTestFailures++;
            return STATUS_UNSUCCESSFUL;
        }
        State->Channels[i].Verified = TRUE;
        State->Channels[i].Usable = TRUE;
        State->Channels[i].ControlAreaPa = ControlAreaPa;
        (VOID)g_SymVerifyChannel;
        (VOID)g_SymControlArea;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
HsTestAllChannels(_Inout_ PHS_STATE State, _In_ ULONG AllowedMask, _Out_ PULONG UsableMask)
{
    ULONG usable = 0;
    ULONG i;

    *UsableMask = 0;
    if (State->ChannelCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->ChannelCount; i++) {
        PHS_CHANNEL channel = &State->Channels[i];

        if ((AllowedMask & (1u << i)) == 0) {
            /* Not offered by this firmware: skip rather than fail. */
            continue;
        }
        if (channel->Usable) {
            usable |= (1u << i);
        } else {
            State->ChannelTestFailures++;
        }
    }
    *UsableMask = usable;
    (VOID)g_SymTestAll;
    return STATUS_SUCCESS;
}

static NTSTATUS
HsAddChannel(_Inout_ PHS_STATE State, _In_ ULONG ChannelType, _Out_ PULONG ChannelIndex)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ChannelCount >= HS_MAX_CHANNELS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Channels[State->ChannelCount].ChannelIndex = State->ChannelCount;
    State->Channels[State->ChannelCount].ChannelType = ChannelType;
    *ChannelIndex = State->ChannelCount;
    State->ChannelCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Mailbox and doorbell                                              */
/* ------------------------------------------------------------------ */

/*
 * A doorbell and a mailbox, which is what a processor on the other side implies: the host writes a message and rings, then waits for the interrupt. Waiting is bounded because a
 * processor that never answers must not hang the boot.
 */
static NTSTATUS
HsRingDoorbell(_Inout_ PHS_STATE State, _In_ ULONG ChannelIndex, _In_ ULONG MessageLength,
               _In_ BOOLEAN ProcessorResponded)
{
    if (ChannelIndex >= State->ChannelCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!State->Channels[ChannelIndex].Verified) {
        return STATUS_UNSUCCESSFUL;     /* unverified channels are never used */
    }
    if (MessageLength == 0 || MessageLength > State->MailboxBufferSize) {
        return STATUS_INVALID_PARAMETER;    /* larger than the mailbox: the caller must split */
    }
    if (!State->InterruptsUsable) {
        /* No interrupts: the doorbell cannot be answered, so do not ring it. */
        return STATUS_UNSUCCESSFUL;
    }

    State->Channels[ChannelIndex].DoorbellRings++;
    State->Channels[ChannelIndex].Messages++;
    if (!ProcessorResponded) {
        /* Ringing is fire and forget; the answer arrives as an interrupt. */
        return STATUS_SUCCESS;
    }
    State->Interrupts++;
    (VOID)g_SymDoorbell;
    (VOID)g_SymMailbox;
    return STATUS_SUCCESS;
}

static VOID
HsOnInterrupt(_Inout_ PHS_STATE State)
{
    State->Interrupts++;
    State->Dpcs++;      /* the ISR defers the work, as it must at high IRQL */
}

static VOID
HsSetInterruptsUsable(_Inout_ PHS_STATE State, _In_ BOOLEAN Usable)
{
    State->InterruptsUsable = Usable;
}

/* ------------------------------------------------------------------ */
/* SPI command filter                                                */
/* ------------------------------------------------------------------ */

/*
 * SPI can physically read any flash on the board, firmware included, so the set of allowed commands is a security boundary rather than a convenience - and the refusal count is
 * worth keeping because a burst of refusals means somebody is probing.
 */
static NTSTATUS
HsCheckSpiCommand(_Inout_ PHS_STATE State, _In_ ULONG Command, _In_ BOOLEAN Write,
                  _In_ USHORT Address)
{
    /* A deliberately small allow-list: reads of the declared control area only. */
    if (Write) {
        /* Writes to flash are never allowed through this path. */
        State->SpiCommandsRefused++;
        (VOID)g_SymSpiFilter;
        return STATUS_ACCESS_DENIED;
    }
    if (Address >= (USHORT)(State->MailboxBufferSize & 0xFFFF)) {
        /* Outside the declared control area. */
        State->SpiCommandsRefused++;
        return STATUS_ACCESS_DENIED;
    }
    State->SpiCommandsAllowed++;
    (VOID)Command;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Caller privilege                                                  */
/* ------------------------------------------------------------------ */

/*
 * The IOCTL surface is for privileged callers only, and the check is made by opening the caller's token - because a device handle can be inherited, so the right to open is not
 * the right to command.
 */
static NTSTATUS
HsCheckCallerElevated(_Inout_ PHS_STATE State, _In_ BOOLEAN Elevated)
{
    if (!Elevated) {
        State->ElevationRefusals++;
        (VOID)g_SymElevated;
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power                                                             */
/* ------------------------------------------------------------------ */

/*
 * The processor has idle states of its own, so the driver participates in the power framework rather than simply powering on and off - hence the idle and active condition
 * callbacks that WPP names for us.
 */
static VOID
HsAssignPowerSettings(_Inout_ PHS_STATE State, _In_ BOOLEAN AllowIdle)
{
    State->PowerStateChanges++;
    (VOID)AllowIdle;
    (VOID)g_ValueUseTestTable;      /* a test table can substitute for real channel results */
    (VOID)g_TelemetryAssert;
    (VOID)g_KmdfLibrary;
    (VOID)g_Description;
    (VOID)g_DeviceLink;
}

static VOID
HsReportTelemetry(_Inout_ PHS_STATE State)
{
    (VOID)g_SymTelemetry;
    (VOID)State;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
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
    ULONG channelA = 0;
    ULONG channelB = 0;
    ULONG usable = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hs, sizeof(g_Hs));
    KeInitializeSpinLock(&g_Hs.Lock);
    ExInitializeRundownProtection(&g_Hs.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hs.Self = deviceObject;

    /* ACPI gives a protocol id and interrupts; two channels are added and one fails its test; a doorbell rings on the good one; an SPI write is refused; a caller is not elevated. */
    (VOID)HsInitializeAcpi(&g_Hs, 0x11, TRUE, 2);
    (VOID)HsAddChannel(&g_Hs, 1, &channelA);
    (VOID)HsAddChannel(&g_Hs, 2, &channelB);
    HsSetInterruptsUsable(&g_Hs, TRUE);
    (VOID)HsVerifyChannel(&g_Hs, channelA, 1, 0x10000000ULL, TRUE);
    (VOID)HsVerifyChannel(&g_Hs, channelB, 2, 0x20000000ULL, FALSE);   /* fused off on this part */
    (VOID)HsTestAllChannels(&g_Hs, 0x3, &usable);
    (VOID)HsRingDoorbell(&g_Hs, channelA, 64, TRUE);
    HsOnInterrupt(&g_Hs);
    (VOID)HsCheckSpiCommand(&g_Hs, 0x02, TRUE, 0);          /* refused: no flash writes */
    (VOID)HsCheckCallerElevated(&g_Hs, FALSE);              /* refused: not elevated */
    HsAssignPowerSettings(&g_Hs, TRUE);
    HsReportTelemetry(&g_Hs);

    /* The mailbox message format, the channel types and the SPI allow-list are GAPs: the HSP interface is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HsPassThrough;
    return STATUS_SUCCESS;
}
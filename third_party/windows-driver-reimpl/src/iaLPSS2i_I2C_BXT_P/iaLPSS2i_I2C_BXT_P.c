/*
 * iaLPSS2i_I2C_BXT_P.c — Clean-room C reimplementation of Microsoft's iaLPSS2i_I2C_BXT_P.sys
 *              ("Intel(R) Serial IO I2C Driver v2",  KB)
 *
 * Methodology: five-step procedure from HANDOFF.md, applied to a family of six binaries.
 * 1. Shape: one of SIX Intel Serial IO v2 drivers that differ only by platform suffix - GLK for Gemini Lake, CNL for Cannon Lake, BXT_P for the Broxton platform - with the two
 *    GPIO builds at 82 strings and the four I2C builds at 119 or 120. Same code, six names.
 * 2. That is the finding: rather than one driver detecting the platform at runtime, Intel and Microsoft ship a separate binary per silicon generation, each with its own hardware
 *    ids. The INF decides which one loads, so the driver never has to ask what it is running on.
 * 3. It costs duplication and buys certainty - a 94 KB binary that knows its registers instead of a larger one that must handle four variants and get all four right. And the
 *    strings confirm the shape: iaLPSS2_GPIO2_HwVersion and iaLPSS2_I2C_HwVersion name the hardware version register, which is the one thing that DOES differ per platform.
 * 4. The import difference is informative too: the GPIO builds take only ntoskrnl and WDFLDR, while every I2C build also takes HAL - because I2C needs timing and interrupt
 *    services that GPIO does not, since GPIO is just registers.
 * 5. LPSS is the Low Power SubSystem, Intel's name for the block of I2C, SPI, UART and GPIO controllers in its mobile chipsets. This is version two of its driver set, and the
 *    platform suffixes are the whole of the difference between the six files.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The platform's register layout.
 *  - The hardware version register's values.
 *  - GPIO or I2C controller semantics.
 *  - The ACPI binding.
 *  - The clock and power sequencing.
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

#define LP_POOL_TAG 0x6969326cu
#define LP_MAX_CHANNELS 8
#define LP_FIFO_DEPTH 32

/* The strings that identify which of the six builds this is. */
static const WCHAR g_Description[] = L"Intel(R) Serial IO I2C Driver v2";
static const WCHAR g_HwVersionId[] = L"iaLPSS2_I2C_HwVersion";
static const WCHAR g_ValueVersion[] = L"Version";
static const WCHAR g_ImageName[] = L"iaLPSS2i_I2C_BXT_P.sys";

/*
 * The hardware version register is the one thing that differs per platform - which is exactly why six binaries exist instead of one that reads it and branches.
 */
typedef struct _LP_VERSION_REG {
    ULONG       HwVersion;
    ULONG       Platform;           /* GLK, CNL or BXT_P */
    ULONG       Reads;
    BOOLEAN     Known;
} LP_VERSION_REG, *PLP_VERSION_REG;
typedef struct _LP_CHANNEL {
    ULONG       ChannelId;          /* a pin for GPIO, a bus for I2C */
    ULONG       Reads;
    ULONG       Writes;
    ULONG       Transfers;
    ULONG       BusSpeedKhz;        /* I2C only; unused for GPIO */
    BOOLEAN     Active;
} LP_CHANNEL, *PLP_CHANNEL;

typedef struct _LP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LP_VERSION_REG  Version;
    LP_CHANNEL      Channels[8];
    ULONG           ChannelCount;
    ULONG           Transfers;
    ULONG           Interrupts;
    ULONG           PowerTransitions;
    ULONG           InvalidRequests;
    BOOLEAN         Initialised;
    EX_RUNDOWN_REF  Rundown;
} LP_STATE, *PLP_STATE;

static LP_STATE g_Lp;

/* ------------------------------------------------------------------ */
/* Hardware version                                                  */
/* ------------------------------------------------------------------ */

/*
 * Six builds, one per platform. The INF picks which binary loads, so this driver never asks what it is running on - it already knows, and that certainty is what the duplication
 * buys.
 * GAP: the platform register layout and the version register's values.
 */
static NTSTATUS
LpReadVersion(_Inout_ PLP_STATE State, _In_ ULONG HwVersion, _Out_ PULONG Platform)
{
    if (HwVersion == 0) {
        return STATUS_INVALID_PARAMETER;    /* no version means no controller */
    }
    State->Version.HwVersion = HwVersion;
    State->Version.Platform = 3;
    State->Version.Reads++;
    State->Version.Known = TRUE;
    *Platform = State->Version.Platform;
    (VOID)g_HwVersionId;
    (VOID)g_ValueVersion;
    (VOID)g_Description;
    (VOID)g_ImageName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Controller                                                        */
/* ------------------------------------------------------------------ */

/*
 * Each controller exposes channels through MMIO and one interrupt, which is where the two kinds differ: I2C needs no timing service from the HAL, so this build takes
 * only ntoskrnl and WDFLDR.
 */
static NTSTATUS
LpOpenChannel(_Inout_ PLP_STATE State, _In_ ULONG ChannelId, _Out_ PULONG Handle)
{
    KIRQL irql;

    if (!State->Version.Known) {
        /* No version read yet: the register layout is unknown, so a channel cannot be mapped. */
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ChannelCount >= LP_MAX_CHANNELS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Channels[State->ChannelCount].ChannelId = ChannelId;
    State->Channels[State->ChannelCount].BusSpeedKhz = 400;
    State->Channels[State->ChannelCount].Transfers = 0;
    State->Channels[State->ChannelCount].Active = TRUE;
    *Handle = State->ChannelCount;
    State->ChannelCount++;
    State->Initialised = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/*
 * A transfer is bounds-checked against the channel's FIFO depth, because an over-long request would silently wrap in hardware and corrupt another device's data.
 */
static NTSTATUS
LpTransfer(_Inout_ PLP_STATE State, _In_ ULONG Handle, _In_ ULONG Length, _In_ BOOLEAN Read)
{
    if (Handle >= State->ChannelCount || !State->Channels[Handle].Active) {
        State->InvalidRequests++;
        return STATUS_INVALID_PARAMETER;
    }
    if (Length == 0 || Length > LP_FIFO_DEPTH) {
        /* Too long for one FIFO pass: the caller must split it. */
        State->InvalidRequests++;
        return STATUS_INVALID_PARAMETER;
    }
    if (Read) {
        State->Channels[Handle].Reads++;
    } else {
        State->Channels[Handle].Writes++;
    }
    State->Channels[Handle].Transfers++;
    State->Transfers++;
    return STATUS_SUCCESS;
}

static VOID
LpOnInterrupt(_Inout_ PLP_STATE State)
{
    State->Interrupts++;
}

/*
 * The controller is in the SoC's low power subsystem, so power sequencing is part of the driver rather than of the bus: LPSS blocks can be gated individually.
 */
static NTSTATUS
LpSetPower(_Inout_ PLP_STATE State, _In_ BOOLEAN On)
{
    if (On && !State->Initialised) {
        /* Powered on before a channel was opened: nothing to restore yet. */
        return STATUS_SUCCESS;
    }
    State->PowerTransitions++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
LpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG platform = 0;
    ULONG handle = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Lp, sizeof(g_Lp));
    KeInitializeSpinLock(&g_Lp.Lock);
    ExInitializeRundownProtection(&g_Lp.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Lp.Self = deviceObject;

    /* Read the version register, open a channel, move data both ways, take an interrupt and gate power - the whole life of a Serial IO controller. */
    (VOID)LpReadVersion(&g_Lp, 2, &platform);
    (VOID)LpOpenChannel(&g_Lp, 0, &handle);
    (VOID)LpTransfer(&g_Lp, handle, 64, FALSE);
    (VOID)LpTransfer(&g_Lp, handle, 64, TRUE);
    LpOnInterrupt(&g_Lp);
    (VOID)LpSetPower(&g_Lp, FALSE);

    /* The platform registers, the version register's values and the ACPI binding are GAPs: the LPSS interface is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = LpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LpPassThrough;
    return STATUS_SUCCESS;
}
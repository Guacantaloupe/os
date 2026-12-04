/*
 * ataport.c — Clean-room C reimplementation of Microsoft's ataport.sys
 *              ("ATAPI Driver Extension")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "ATAPI Driver Extension"; three DLLs - ntoskrnl, HAL
 *    and WMILIB.
 * 2. The string table names the whole chain, which is rare and useful:
 *      pciidex.sys   PCI IDE controller driver (bus enumeration)
 *      ataport.sys   this driver: the ATA port and protocol layer
 *      atapi.sys     the miniport (last round): SCSI CDB over ATA registers
 *      dumpata.sys   the crash-dump ATA driver
 *    ataport is the PORT driver: it defines the miniport interface that atapi fills
 *    in, and it owns the ATA protocol - command queueing, timeouts, error handling,
 *    timing. The HAL import shows it touches I/O PORT space and interrupts directly,
 *    because ATA is port-mapped I/O rather than memory-mapped.
 * 3. DeviceTimingMode and DeviceTimingModeSupported are the most important
 *    compatibility data in the ATA world: an old drive may support only PIO mode 0
 *    (very slow) while a newer one supports UDMA 6. The driver must pick from what
 *    the device reports - choose too fast and you get timeouts, choose wrong and you
 *    get corrupt data.
 *    ScsiDeviceType and DeviceType come from the IDENTIFY data. DeviceDump* with
 *    DeviceDumpVendorGPLogAddress (General Purpose Log address) shows the dump path
 *    can pull diagnostics out of the device's own log area, and the
 *    Storage\StorageTelemetry key is where telemetry goes.
 * 4. Compared with the other port drivers in this project (USBPORT, StorPort, NDIS),
 *    ataport is the only one that reaches the hardware through the HAL's port I/O,
 *    because the architecture it serves is from the ISA era.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The miniport callback table.
 *  - Timing-mode selection and the fallback ladder.
 *  - Command queueing and device-select timing.
 *  - The crash-dump path.
 *  - The telemetry fields and format.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef STATUS_DEVICE_NOT_READY
#define STATUS_DEVICE_NOT_READY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define AP_POOL_TAG 0x70617461u   /* 'atap' */
#define AP_MAX_DEVICES 2          /* master and slave on one channel */

/* Observed strings. */
static const WCHAR g_PciIdexName[] = L"pciidex.sys";
static const WCHAR g_AtapiName[] = L"atapi.sys";
static const WCHAR g_DumpataName[] = L"dumpata.sys";
static const WCHAR g_ValueScsiDeviceType[] = L"ScsiDeviceType";
static const WCHAR g_ValueDeviceType[] = L"DeviceType";
static const WCHAR g_ValueTimingMode[] = L"DeviceTimingMode";
static const WCHAR g_ValueTimingModeSupported[] = L"DeviceTimingModeSupported";
static const WCHAR g_ValueScanCount[] = L"ScanCount";
static const WCHAR g_ValueDumpLevel[] = L"DeviceDumpLevel";
static const WCHAR g_ValueDumpMaxSize[] = L"DeviceDumpMaxSize";
static const WCHAR g_ValueDumpGpLog[] = L"DeviceDumpVendorGPLogAddress";
static const WCHAR g_TelemetryKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Storage\\StorageTelemetry";

/*
 * ATA transfer timing modes. Each has a period in nanoseconds; picking one the
 * device does not support produces either timeouts or corrupt data.
 */
typedef enum _AP_TIMING {
    ApPio0 = 0,
    ApPio1,
    ApPio2,
    ApPio3,
    ApPio4,
    ApMwdma0,
    ApMwdma1,
    ApMwdma2,
    ApUdma0,
    ApUdma1,
    ApUdma2,
    ApUdma3,
    ApUdma4,
    ApUdma5,
    ApUdma6,
    ApTimingCount
} AP_TIMING;

typedef struct _AP_DEVICE {
    ULONG       DeviceIndex;        /* 0 = master, 1 = slave */
    ULONG       ScsiDeviceType;     /* from IDENTIFY */
    ULONG       TimingSupported;    /* bitmask of AP_TIMING */
    AP_TIMING   TimingMode;         /* chosen */
    ULONG       Timeouts;
    ULONG       CommandsIssued;
    BOOLEAN     Present;
} AP_DEVICE, *PAP_DEVICE;

typedef struct _AP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AP_DEVICE       Devices[AP_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           DumpLevel;
    ULONG           DumpMaxSize;
    ULONG           ScanCount;
    BOOLEAN         DumpSupported;
    EX_RUNDOWN_REF  Rundown;
} AP_STATE, *PAP_STATE;

static AP_STATE g_Ap;

/* ------------------------------------------------------------------ */
/* Timing selection                                                  */
/* ------------------------------------------------------------------ */

/*
 * Fastest mode the device reports wins; if a transfer later fails the ladder steps
 * DOWN, never up. That direction matters: promoting on success would make an
 * intermittent cable look like a fast drive and produce silent corruption.
 * GAP: the failure threshold before stepping down.
 */
static AP_TIMING
ApSelectTiming(_In_ ULONG SupportedMask)
{
    AP_TIMING candidate;

    for (candidate = (AP_TIMING)(ApTimingCount - 1); candidate >= ApPio0;
         candidate = (AP_TIMING)(candidate - 1)) {
        if ((SupportedMask & (1u << (ULONG)candidate)) != 0) {
            return candidate;
        }
    }
    return ApPio0;
}

static VOID
ApStepDown(_Inout_ PAP_DEVICE Device)
{
    if (Device->TimingMode > ApPio0) {
        Device->TimingMode = (AP_TIMING)(Device->TimingMode - 1);
    }
}

/* ------------------------------------------------------------------ */
/* Device discovery                                                  */
/* ------------------------------------------------------------------ */

/*
 * A channel has at most a master and a slave. Device presence and type come from
 * IDENTIFY DEVICE / IDENTIFY PACKET DEVICE.
 * GAP: the IDENTIFY exchange and the type codes.
 */
static NTSTATUS
ApAddDevice(_Inout_ PAP_STATE State, _In_ ULONG DeviceIndex, _In_ ULONG ScsiDeviceType,
            _In_ ULONG TimingSupported)
{
    KIRQL irql;
    PAP_DEVICE device;

    if (DeviceIndex >= AP_MAX_DEVICES) {
        return STATUS_UNSUCCESSFUL;         /* only master and slave exist */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    device = &State->Devices[DeviceIndex];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceIndex = DeviceIndex;
    device->ScsiDeviceType = ScsiDeviceType;
    device->TimingSupported = TimingSupported;
    device->TimingMode = ApSelectTiming(TimingSupported);
    device->Present = TRUE;
    if (State->DeviceCount <= DeviceIndex) {
        State->DeviceCount = DeviceIndex + 1;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueScsiDeviceType;
    (VOID)g_ValueDeviceType;
    (VOID)g_ValueTimingModeSupported;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Command issue                                                     */
/* ------------------------------------------------------------------ */

/*
 * Selecting a device means writing the drive/head register with the master or slave
 * bit AND waiting for it to settle. Doing it too fast is a classic source of
 * "device not ready" errors on old hardware.
 * GAP: the device-select delay and the command queue.
 */
static NTSTATUS
ApIssue(_Inout_ PAP_STATE State, _In_ ULONG DeviceIndex)
{
    PAP_DEVICE device;
    NTSTATUS status = STATUS_SUCCESS;

    if (DeviceIndex >= AP_MAX_DEVICES) {
        return STATUS_UNSUCCESSFUL;
    }

    device = &State->Devices[DeviceIndex];
    if (!device->Present) {
        return STATUS_DEVICE_NOT_READY;
    }

    device->CommandsIssued++;

    /* On timeout, step the timing ladder down rather than retrying at the same
     * speed - a too-fast mode will keep failing. */
    if (device->Timeouts > 0 && device->Timeouts % 3 == 0) {
        ApStepDown(device);
    }

    (VOID)g_ValueTimingMode;
    (VOID)g_ValueScanCount;
    return status;
}

/* ------------------------------------------------------------------ */
/* Crash dump                                                        */
/* ------------------------------------------------------------------ */

/*
 * The dump path is a separate, minimal driver (dumpata.sys) because at crash time
 * the full stack is gone. What lives here is the configuration: how much to dump
 * and where the device's General Purpose Log can be read.
 * GAP: what the GPL area contains and how it is interpreted.
 */
static BOOLEAN
ApDumpConfigured(_In_ PAP_STATE State)
{
    if (State->DumpMaxSize == 0) {
        return FALSE;
    }
    (VOID)g_DumpataName;
    (VOID)g_ValueDumpLevel;
    (VOID)g_ValueDumpMaxSize;
    (VOID)g_ValueDumpGpLog;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
ApPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Ap, sizeof(g_Ap));
    KeInitializeSpinLock(&g_Ap.Lock);
    ExInitializeRundownProtection(&g_Ap.Rundown);
    g_Ap.DumpMaxSize = 0;
    g_Ap.DumpLevel = 0;

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_CONTROLLER, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ap.Self = deviceObject;

    /* A master disk supporting up to UDMA 5, and no slave. */
    (VOID)ApAddDevice(&g_Ap, 0, 0 /* direct access block device */,
                      (1u << (ULONG)ApUdma5) | (1u << (ULONG)ApUdma2) |
                      (1u << (ULONG)ApPio4));
    (VOID)ApIssue(&g_Ap, 0);
    (VOID)ApDumpConfigured(&g_Ap);

    (VOID)g_PciIdexName;
    (VOID)g_AtapiName;
    (VOID)g_TelemetryKey;
    (VOID)IoWMIRegistrationControl;
    /* The miniport callback table registration is a GAP: ataport.h is not in this
     * header set, so it is recorded rather than stubbed. HAL port I/O
     * (READ_PORT_USHORT and friends) is likewise recorded. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ApPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ApPassThrough;
    return STATUS_SUCCESS;
}
/*
 * ipmidrv.c — Clean-room C reimplementation of Microsoft's ipmidrv.sys
 *              ("WMI IPMI DRIVER", 175 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "WMI IPMI DRIVER"; four DLLs - PSHED.dll, ntoskrnl, HAL and WMILIB. The PSHED import is the interesting one.
 * 2. IPMI is out-of-band server management implemented by a baseboard management controller that runs on its own power, independent of
 *    the CPU and the operating system. So remote power cycling, sensor reading, the event log and serial-over-LAN all work when the OS
 *    is dead - which is what makes unattended datacentres possible and what sits behind iLO and iDRAC.
 * 3. PSHED is Platform Specific Hardware Error Driver, part of the WHEA machinery, and importing it is what tells us the role of this
 *    driver in error reporting: the BMC is an authoritative source of hardware faults - ECC errors, machine checks, PCIe AER - and this
 *    driver feeds them to PSHED, which passes them to WHEA, which surfaces them in the event log. Storport already appears in this
 *    project as the device-driver side of WHEA; this is the out-of-band side. Two sources of hardware error data, one framework.
 * 4. The ten timing parameters are all about one hostile transport. SSIF rides SMBus: two wires, 100 to 400 kHz, shared and prone to
 *    collision, while a single IPMI command can take tens of milliseconds inside the BMC. So the driver must poll a busy flag (BusyWait*),
 *    set timeouts (CommandWait*, IpmbWait*), retry (SsifRetry*), and even probe for the BMC's slave address because some boards do not use
 *    the standard one. Slow bus plus slow device, the same engineering problem as iai2c's clock stretching.
 * 5. ReasonCode and Comment live under CurrentVersion\Reliability\shutdown, which is where the reliability monitor records why a machine
 *    went down. The BMC can command a shutdown, and without this an operator-initiated power-off would be booked as an unexpected crash -
 *    so an external entity's action is attributed inside the OS. Practical bookkeeping, and a neat instance of something outside the OS
 *    changing what the OS believes about itself.
 * 6. The trust paradox is worth stating. IPMI's whole value is being independent of the OS, which also means it is outside the OS's
 *    security policy: historically weak or absent authentication, capabilities the OS cannot match, and traffic the OS cannot see because
 *    it never touches the network stack. It is among the most neglected attack surfaces in servers. And this driver is the single
 *    interface between the OS and that uncontrolled channel - it lets the OS use the BMC and lets the BMC influence the OS.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full IPMI message format.
 *  - SSIF details.
 *  - Sensor type decoding.
 *  - The PSHED interface.
 *  - The WMI class definitions.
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
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define IP_POOL_TAG 0x646d7069u   /* 'ipmd' */
#define IP_DEFAULT_BMC_ADDRESS 0x20   /* the standard SMBus address, not always used */

/* Observed strings: all of them are timing, because the transport is hostile. */
static const WCHAR g_ValueSsifRetryCount[] = L"SsifRetryCount";
static const WCHAR g_ValueSsifRetryDelay[] = L"SsifRetryDelay";
static const WCHAR g_ValueCommandWait[] = L"CommandWaitTimeoutPeriod";
static const WCHAR g_ValueIpmbWait[] = L"IpmbWaitTimeoutPeriod";
static const WCHAR g_ValueBusyWaitPeriod[] = L"BusyWaitPeriod";
static const WCHAR g_ValueBusyWaitTimeout[] = L"BusyWaitTimeout";
static const WCHAR g_ValueSlaveDetect[] = L"SlaveAddressDetectionMethod";
static const WCHAR g_ValueIpmbDetection[] = L"IpmbMessageDetectionMode";
static const WCHAR g_ReliabilityKey[] =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Reliability\\shutdown";
static const WCHAR g_ValueReasonCode[] = L"ReasonCode";
static const WCHAR g_ValueComment[] = L"Comment";

/* The transport variants IPMI allows; SSIF is the one SMBus uses. */
typedef enum _IP_TRANSPORT {
    IpTransportKcs = 0,
    IpTransportSmic,
    IpTransportBt,
    IpTransportSsif               /* SMBus: slow, shared, collision-prone */
} IP_TRANSPORT;

/* What a hardware fault report turns into downstream. */
typedef enum _IP_ERROR_CLASS {
    IpErrorNone = 0,
    IpErrorEcc,                   /* memory corrected or uncorrected */
    IpErrorMachineCheck,          /* CPU */
    IpErrorPcieAer,               /* bus */
    IpErrorThermal
} IP_ERROR_CLASS;

typedef struct _IP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IP_TRANSPORT    Transport;
    UCHAR           BmcAddress;
    ULONG           SsifRetryCount;
    ULONG           SsifRetryDelay;
    ULONG           CommandWaitTimeout;
    ULONG           IpmbWaitTimeout;
    ULONG           BusyWaitPeriod;
    ULONG           BusyWaitTimeout;
    ULONG           Commands;
    ULONG           Retries;
    ULONG           Timeouts;
    ULONG           BusyPolls;
    ULONG           ErrorsReported;
    ULONG           ShutdownsFromBmc;
    BOOLEAN         AddressDetected;
    BOOLEAN         PshedRegistered;
    EX_RUNDOWN_REF  Rundown;
} IP_STATE, *PIP_STATE;

static IP_STATE g_Ip;

/* ------------------------------------------------------------------ */
/* Transport                                                         */
/* ------------------------------------------------------------------ */

/*
 * A command is: wait until the BMC stops signalling busy, send, wait for a reply within CommandWaitTimeout, and retry up to
 * SsifRetryCount. Every one of those numbers exists because SMBus is slow and shared while the BMC is slow to answer - a single command
 * can occupy tens of milliseconds.
 * GAP: the SMBus transaction itself.
 */
static NTSTATUS
IpSendCommand(_Inout_ PIP_STATE State, _In_ UCHAR Command, _In_ ULONG ElapsedMs,
              _In_ BOOLEAN BmcBusy)
{
    ULONG attempt;

    for (attempt = 0; attempt <= State->SsifRetryCount; attempt++) {
        if (BmcBusy) {
            /* Poll the busy flag rather than failing straight away. */
            State->BusyPolls++;
            if (ElapsedMs > State->BusyWaitTimeout) {
                State->Timeouts++;
                (VOID)g_ValueBusyWaitPeriod;
                (VOID)g_ValueBusyWaitTimeout;
                return STATUS_DEVICE_BUSY;
            }
            continue;
        }
        if (ElapsedMs > State->CommandWaitTimeout) {
            State->Timeouts++;
            (VOID)g_ValueCommandWait;
            (VOID)g_ValueIpmbWait;
            (VOID)g_ValueIpmbDetection;
            return STATUS_IO_TIMEOUT;
        }

        State->Commands++;
        (VOID)Command;
        (VOID)g_ValueSsifRetryCount;
        (VOID)g_ValueSsifRetryDelay;
        return STATUS_SUCCESS;
    }

    State->Retries++;
    return STATUS_IO_TIMEOUT;
}

/*
 * Some boards do not put the BMC at the standard address, so it has to be found - one of the few strings in this driver that is not about
 * timing.
 */
static NTSTATUS
IpDetectBmcAddress(_Inout_ PIP_STATE State, _In_ UCHAR Probed, _In_ BOOLEAN Responded)
{
    if (Responded) {
        State->BmcAddress = Probed;
        State->AddressDetected = TRUE;
        (VOID)g_ValueSlaveDetect;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Hardware errors                                                   */
/* ------------------------------------------------------------------ */

/*
 * The BMC sees faults the OS may not: ECC errors, machine checks, PCIe errors, thermal events. Feeding them to PSHED - the platform
 * specific hardware error driver - is what puts them into WHEA and thence the event log. Storport does the same job from the device side.
 * GAP: the PSHED registration and the error record format.
 */
static NTSTATUS
IpReportError(_Inout_ PIP_STATE State, _In_ IP_ERROR_CLASS Class)
{
    if (!State->PshedRegistered) {
        return STATUS_UNSUCCESSFUL;     /* nowhere to report to */
    }
    if (Class == IpErrorNone || Class > IpErrorThermal) {
        return STATUS_INVALID_PARAMETER;
    }
    State->ErrorsReported++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Shutdown                                                          */
/* ------------------------------------------------------------------ */

/*
 * A BMC-commanded shutdown is not a crash, and the reliability monitor must be told so - otherwise every planned remote power-off would
 * be recorded as an unexpected one, and the machine's reliability report would be a work of fiction.
 */
static NTSTATUS
IpRecordBmcShutdown(_Inout_ PIP_STATE State, _In_ ULONG ReasonCode)
{
    State->ShutdownsFromBmc++;
    (VOID)g_ReliabilityKey;
    (VOID)g_ValueReasonCode;
    (VOID)g_ValueComment;
    (VOID)ReasonCode;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

static VOID
IpLoadTimings(_Inout_ PIP_STATE State)
{
    State->SsifRetryCount = 3;
    State->SsifRetryDelay = 10;
    State->CommandWaitTimeout = 1000;
    State->IpmbWaitTimeout = 2000;
    State->BusyWaitPeriod = 1;
    State->BusyWaitTimeout = 500;
    State->BmcAddress = IP_DEFAULT_BMC_ADDRESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
IpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Ip, sizeof(g_Ip));
    KeInitializeSpinLock(&g_Ip.Lock);
    ExInitializeRundownProtection(&g_Ip.Rundown);
    g_Ip.Transport = IpTransportSsif;
    g_Ip.PshedRegistered = TRUE;        /* GAP: PshedRegisterPlugin */
    IpLoadTimings(&g_Ip);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ip.Self = deviceObject;

    /* The BMC answers at its standard address, one command succeeds, an ECC error is reported, then the BMC asks for a shutdown. */
    (VOID)IpDetectBmcAddress(&g_Ip, IP_DEFAULT_BMC_ADDRESS, TRUE);
    (VOID)IpSendCommand(&g_Ip, 0x01 /* Get Device ID */, 5, FALSE);
    (VOID)IpSendCommand(&g_Ip, 0x02, 5, TRUE);          /* busy: polled until timeout */
    (VOID)IpReportError(&g_Ip, IpErrorEcc);
    (VOID)IpRecordBmcShutdown(&g_Ip, 0x80000000);

    /* The SMBus transactions, the PSHED registration and the WMI classes are GAPs: the IPMI and PSHED headers are not in this header set,
     * so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IpPassThrough;
    return STATUS_SUCCESS;
}
/*
 * hidi2c.c — Clean-room C reimplementation of Microsoft's hidi2c.sys
 *              ("I2C HID Miniport Driver", 128 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "I2C HID Miniport Driver"; three DLLs - ntoskrnl, WppRecorder and WDFLDR.
 * 2. It completes FIVE HID transports in this project: hidusb, hidbth, hidir, hidspi with HidSpiCx, and now I2C.
 * 3. hidi2c and hidspi are not symmetric, and the asymmetry is informative: hidi2c implements HIDI2C entirely by
 *    itself, while hidspi needs the HidSpiCx class extension to hold the protocol. HIDI2C is the simpler protocol -
 *    I2C has addressing and acknowledgements - so it does not need one. Whether a transport needs a class extension
 *    turns out to be a direct function of its protocol's complexity.
 * 4. The "@System32\drivers\hidi2c.sys" string is the first @-prefixed path in this project. The prefix marks an
 *    indirect string - a pointer to where the content lives - which is common in INF files and the registry; its
 *    presence in the binary suggests the driver keeps its own path for introspection or reload.
 * 5. "%s,#%d;%s" also appears in HidSpiCx (round 260), and that second sighting is what upgrades it from a guess to an
 *    inference: it belongs to shared HID transport code, not to one driver's peculiarity. Cross-driver string comparison
 *    is doing real work here.
 * 6. WasResetOnTeardown and LastTeardownFatalError are the most valuable strings. A HIDI2C device - a touchscreen, a
 *    touchpad - can be left in an indeterminate state when its driver is unloaded or restarted, and a freshly loaded
 *    driver then talks to a device stuck mid-conversation: touch stops working, coordinates go wrong, or the device goes
 *    silent entirely. So the driver RESETS on teardown to force the device back to a known state, records whether that
 *    worked, and remembers the last failure so the next load knows the device may be suspect. That is state memory
 *    across load cycles, the same instinct as wimmount's generation counter.
 * 7. The lesson in it is not in any specification: reset-on-teardown is experience, not a requirement, and such
 *    empirical rules are often the most valuable knowledge a driver contains - they exist only in the code.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The HIDI2C command format.
 *  - Interrupt handling.
 *  - The power state machine.
 *  - What happens after a failed reset.
 *  - The interface to hidclass.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_DATA_ERROR
#define STATUS_DEVICE_DATA_ERROR ((NTSTATUS)0xC000009CL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define HI_POOL_TAG 0x32696468u   /* 'hdi2' */
#define HI_MAX_INSTANCES 4
#define HI_MAX_REPORT 64

/* Observed strings. */
static const WCHAR g_DriverPath[] = L"@System32\\drivers\\hidi2c.sys";
static const WCHAR g_FormatString[] = L"%s,#%d;%s";
static const WCHAR g_ValueWasReset[] = L"WasResetOnTeardown";
static const WCHAR g_ValueLastFatal[] = L"LastTeardownFatalError";
static const WCHAR g_CommandRegisterName[] = L"CommandRegister";

/* The HIDI2C command register operations, which are how the host drives the device at all. */
typedef enum _HI_COMMAND {
    HiCommandReset = 0,
    HiCommandGetReportDescriptor,
    HiCommandSetPower,
    HiCommandGetReport,
    HiCommandSetReport
} HI_COMMAND;

typedef enum _HI_POWER {
    HiPowerOn = 0,
    HiPowerSleep
} HI_POWER;

/* One touch controller on the bus. */
typedef struct _HI_INSTANCE {
    ULONG       InstanceId;
    UCHAR       SlaveAddress;
    HI_POWER    Power;
    USHORT      ReportDescriptorLength;
    ULONG       ReportsReceived;
    ULONG       Interrupts;
    ULONG       Resets;
    BOOLEAN     ResetOnTeardown;
    BOOLEAN     LastTeardownFailed;
    BOOLEAN     Started;
} HI_INSTANCE, *PHI_INSTANCE;

typedef struct _HI_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    HI_INSTANCE     Instances[HI_MAX_INSTANCES];
    ULONG           InstanceCount;
    ULONG           CommandWrites;
    ULONG           DescriptorReads;
    ULONG           CommandTimeouts;
    ULONG           TeardownResets;
    ULONG           TeardownFailures;
    BOOLEAN         Attached;
    EX_RUNDOWN_REF  Rundown;
} HI_STATE, *PHI_STATE;

static HI_STATE g_Hi;

/* ------------------------------------------------------------------ */
/* Command register                                                  */
/* ------------------------------------------------------------------ */

/*
 * Every operation goes through the command register: the host writes the opcode, the device executes it, and the result
 * comes back in a report. There is no other channel, so a failed command write means the device is not listening.
 * GAP: the register address map and the response handling.
 */
static NTSTATUS
HiWriteCommand(_Inout_ PHI_STATE State, _In_ ULONG InstanceId, _In_ HI_COMMAND Command,
               _In_ ULONG Parameter)
{
    PHI_INSTANCE instance = NULL;
    ULONG i;

    if (Command > HiCommandSetReport) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->InstanceCount; i++) {
        if (State->Instances[i].InstanceId == InstanceId) {
            instance = &State->Instances[i];
            break;
        }
    }
    if (instance == NULL || !instance->Started) {
        return STATUS_UNSUCCESSFUL;
    }

    /* GAP: the I2C write to the command register. */
    State->CommandWrites++;
    (VOID)g_CommandRegisterName;

    if (Command == HiCommandGetReportDescriptor) {
        State->DescriptorReads++;
        instance->ReportDescriptorLength = (USHORT)Parameter;
    }
    if (Command == HiCommandReset) {
        instance->Resets++;
    }
    if (Command == HiCommandSetPower) {
        instance->Power = (Parameter == 0) ? HiPowerOn : HiPowerSleep;
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Interrupt                                                         */
/* ------------------------------------------------------------------ */

/*
 * The device pulls an interrupt line when it has a report, so the driver never polls. A missed interrupt is invisible -
 * the device simply appears idle - which is why the teardown reset exists.
 */
static NTSTATUS
HiOnInterrupt(_Inout_ PHI_STATE State, _In_ ULONG InstanceId, _In_ ULONG ReportLength)
{
    ULONG i;

    if (ReportLength == 0 || ReportLength > HI_MAX_REPORT) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->InstanceCount; i++) {
        if (State->Instances[i].InstanceId != InstanceId) {
            continue;
        }
        State->Instances[i].Interrupts++;
        State->Instances[i].ReportsReceived++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Teardown                                                          */
/* ------------------------------------------------------------------ */

/*
 * The reset is the whole point. A touch controller whose driver was unloaded or crashed sits in an unknown protocol
 * state, and a freshly loaded driver speaking to it produces no touch at all. So the device is forced back to a known
 * state on the way out - and the failure of that reset is remembered, so the next load knows to be suspicious.
 * This rule is not in any specification; it is experience, and it only exists in the code.
 * GAP: the reset sequence itself and where the record persists.
 */
static NTSTATUS
HiTeardown(_Inout_ PHI_STATE State, _In_ ULONG InstanceId, _In_ BOOLEAN ResetSucceeded)
{
    ULONG i;

    for (i = 0; i < State->InstanceCount; i++) {
        PHI_INSTANCE instance = &State->Instances[i];

        if (instance->InstanceId != InstanceId) {
            continue;
        }
        if (!instance->ResetOnTeardown) {
            return STATUS_SUCCESS;          /* policy says leave it alone */
        }

        instance->Started = FALSE;
        State->TeardownResets++;
        (VOID)g_ValueWasReset;

        if (!ResetSucceeded) {
            instance->LastTeardownFailed = TRUE;
            State->TeardownFailures++;
            (VOID)g_ValueLastFatal;
            return STATUS_DEVICE_DATA_ERROR;    /* the device may be wedged for the next driver */
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Instances                                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS
HiAddInstance(_Inout_ PHI_STATE State, _In_ UCHAR SlaveAddress, _Out_ PULONG InstanceId)
{
    KIRQL irql;
    PHI_INSTANCE instance;

    if (SlaveAddress > 0x7F) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->InstanceCount >= HI_MAX_INSTANCES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    instance = &State->Instances[State->InstanceCount++];
    RtlZeroMemory(instance, sizeof(*instance));
    instance->InstanceId = State->InstanceCount;
    instance->SlaveAddress = SlaveAddress;
    instance->Power = HiPowerOn;
    instance->ResetOnTeardown = TRUE;       /* the empirical rule, on by default */
    instance->Started = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *InstanceId = instance->InstanceId;
    (VOID)g_DriverPath;
    (VOID)g_FormatString;
    return STATUS_SUCCESS;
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
    ULONG instanceId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hi, sizeof(g_Hi));
    KeInitializeSpinLock(&g_Hi.Lock);
    ExInitializeRundownProtection(&g_Hi.Rundown);
    g_Hi.Attached = TRUE;               /* GAP: the KMDF class registration */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KEYBOARD,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hi.Self = deviceObject;

    /* A touch controller at 0x2C: reset, descriptor, one interrupt, then a clean teardown. */
    (VOID)HiAddInstance(&g_Hi, 0x2C, &instanceId);
    (VOID)HiWriteCommand(&g_Hi, instanceId, HiCommandReset, 0);
    (VOID)HiWriteCommand(&g_Hi, instanceId, HiCommandGetReportDescriptor, 256);
    (VOID)HiOnInterrupt(&g_Hi, instanceId, 8);
    (VOID)HiTeardown(&g_Hi, instanceId, TRUE);

    /* The KMDF registration and the I2C/GPIO interfaces are GAPs: wdf.h, spbcx.h and gpioclx.h are not in this header
     * set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HiPassThrough;
    return STATUS_SUCCESS;
}
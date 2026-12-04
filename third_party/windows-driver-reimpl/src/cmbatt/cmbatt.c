/*
 * cmbatt.c — Clean-room C reimplementation of Microsoft's CmBatt.sys
 *             ("Control Method Battery Driver", 96 KB, 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Control Method Battery Driver"; three DLLs - ntoskrnl, WMILIB and BATTC.
 * 2. It sits BELOW battc (round 199). battc is the class driver that defines the battery interface; this is one
 *    implementation of it, reading the battery through ACPI control methods. hidbatt (round 198) is the other
 *    implementation, for HID batteries such as a peripheral's. So the battery stack here is three drivers, with
 *    two miniports representing two sources of battery information.
 * 3. "Control Method" means exactly that - AML methods rather than fixed registers - because smart battery
 *    layouts are not uniform and the firmware needs to execute logic, such as deriving runtime from a discharge
 *    curve. So CmBatt finds the ACPI battery device (PNP0C0A), calls _BST for status, _BIF for information and
 *    _BIX for the extended form, and translates the results into battc's interface.
 * 4. BatteryFeaturesGranted is the interesting string: battery features are GRADED, not all present everywhere,
 *    and have to be granted. WaitWakeEnabled covers wake-on-low-battery, and PopBatteryTestFlags is Power
 *    Policy's battery test switch.
 * 5. The reliability point deserves emphasis. AML comes from firmware and can return an error, hang in a loop -
 *    which has really happened - or return inconsistent data such as a remaining capacity larger than the design
 *    capacity. So every ACPI call needs a timeout, every result needs validation, and the driver must report the
 *    last good value rather than a zero. Firmware is not trusted, and the driver defends: the same theme as
 *    bthmini's HCI length check (round 232) and iai2c's clock stretching (round 229).
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full ACPI battery method parse.
 *  - Battery event handling.
 *  - The WMI class definitions.
 *  - How features are granted.
 *  - Multi-battery systems.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define CB_POOL_TAG 0x74616263u   /* 'cbat' */
#define CB_MAX_BATTERIES 2
#define CB_ACPI_TIMEOUT_MS 500

/* Observed strings. */
static const WCHAR g_AcpiParametersKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\ACPI\\Parameters";
static const WCHAR g_ValueWaitWake[] = L"WaitWakeEnabled";
static const WCHAR g_ValueFeaturesGranted[] = L"BatteryFeaturesGranted";
static const WCHAR g_ValueTestFlags[] = L"PopBatteryTestFlags";

/* The ACPI battery device id, and the methods that describe it. */
#define CB_ACPI_BATTERY_ID 0x0C0A     /* PNP0C0A */

/* What _BST reports. */
typedef enum _CB_STATE {
    CbStateDischarging = 0,
    CbStateCharging,
    CbStateCritical
} CB_STATE;

/* One battery, as the class driver sees it. */
typedef struct _CB_BATTERY {
    ULONG       BatteryId;
    CB_STATE    State;
    ULONG       RemainingCapacity;      /* mWh */
    ULONG       DesignCapacity;         /* mWh */
    ULONG       PresentVoltage;         /* mV */
    ULONG       PresentRate;            /* mW, 0 when idle */
    ULONG       LastGoodRemaining;      /* the value we report if a call fails */
    ULONG       AcpiTimeouts;
    ULONG       ValidationFailures;
    ULONG64     LastUpdateTick;
    BOOLEAN     Present;
    BOOLEAN     Critical;
} CB_BATTERY, *PCB_BATTERY;

typedef struct _CB_STATE_BLOCK {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    CB_BATTERY      Batteries[CB_MAX_BATTERIES];
    ULONG           BatteryCount;
    ULONG64         CurrentTick;
    ULONG           MethodCalls;
    ULONG           WaitWakeEnabled;
    ULONG           FeaturesGranted;
    ULONG           WmiQueries;
    EX_RUNDOWN_REF  Rundown;
} CB_STATE_BLOCK, *PCB_STATE_BLOCK;

static CB_STATE_BLOCK g_Cb;

/* ------------------------------------------------------------------ */
/* ACPI calls                                                        */
/* ------------------------------------------------------------------ */

/*
 * Every AML call is bounded. An infinite loop inside a firmware method is not hypothetical, and a battery
 * query that never returns would hang the power subsystem's polling thread.
 * GAP: the actual ACPI evaluation request and the AML object conversion.
 */
static NTSTATUS
CbEvaluateMethod(_Inout_ PCB_STATE_BLOCK State, _In_ ULONG BatteryId, _In_ ULONG MethodId,
                 _Out_ PULONG Result)
{
    State->MethodCalls++;

    /* GAP: IoBuildDeviceIoControlRequest(IOCTL_ACPI_EVAL_METHOD) with a timeout. */
    if (MethodId == 0xFFFFFFFF) {
        State->Batteries[BatteryId].AcpiTimeouts++;
        return STATUS_IO_TIMEOUT;
    }

    *Result = 0;
    (VOID)g_AcpiParametersKey;
    (VOID)CB_ACPI_TIMEOUT_MS;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Validation                                                        */
/* ------------------------------------------------------------------ */

/*
 * Firmware lies, and the lies are mundane: a remaining capacity greater than the design capacity, a negative
 * rate, a voltage of zero while discharging. None of it may reach the user as a number, because the power
 * policy acts on these values.
 */
static BOOLEAN
CbValidateReading(_In_ PCB_BATTERY Battery, _In_ ULONG Remaining, _In_ ULONG Design,
                  _In_ ULONG Voltage)
{
    (VOID)Battery;                      /* the pack identity is not needed to judge a reading */
    if (Design == 0) {
        return FALSE;                   /* no design capacity: nothing to compare against */
    }
    if (Remaining > Design) {
        return FALSE;                   /* absurd: more charge than the pack holds */
    }
    if (Voltage == 0 && Remaining > 0) {
        return FALSE;                   /* charge with no voltage is not a reading */
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Status                                                            */
/* ------------------------------------------------------------------ */

/*
 * The update path is where validation and caching meet: a failed or absurd reading does not become the current
 * state, the last good value is reported instead. Reporting zero would look like an empty battery and could
 * trigger a shutdown.
 * GAP: the _BST/_BIF/_BIX field layouts.
 */
static NTSTATUS
CbUpdateBattery(_Inout_ PCB_STATE_BLOCK State, _In_ ULONG BatteryId,
                _In_ ULONG Remaining, _In_ ULONG Design, _In_ ULONG Voltage, _In_ ULONG Rate)
{
    PCB_BATTERY battery;
    KIRQL irql;

    if (BatteryId >= State->BatteryCount) {
        return STATUS_INVALID_PARAMETER;
    }
    battery = &State->Batteries[BatteryId];

    if (!CbValidateReading(battery, Remaining, Design, Voltage)) {
        battery->ValidationFailures++;
        /* Keep the last good value; do not publish nonsense. */
        battery->RemainingCapacity = battery->LastGoodRemaining;
        (VOID)g_ValueTestFlags;
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    battery->RemainingCapacity = Remaining;
    battery->LastGoodRemaining = Remaining;
    battery->DesignCapacity = Design;
    battery->PresentVoltage = Voltage;
    battery->PresentRate = Rate;
    battery->LastUpdateTick = State->CurrentTick;

    /* Charging or discharging is inferred from the sign convention _BST uses. */
    if (Rate == 0) {
        battery->State = CbStateDischarging;
    } else {
        battery->State = CbStateCharging;
    }
    battery->Critical = (Design != 0 && Remaining * 100 < Design * 3) ? TRUE : FALSE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

static NTSTATUS
CbAddBattery(_Inout_ PCB_STATE_BLOCK State, _Out_ PULONG BatteryId)
{
    KIRQL irql;
    PCB_BATTERY battery;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->BatteryCount >= CB_MAX_BATTERIES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    battery = &State->Batteries[State->BatteryCount++];
    RtlZeroMemory(battery, sizeof(*battery));
    battery->BatteryId = State->BatteryCount;
    battery->Present = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *BatteryId = battery->BatteryId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Wake and WMI                                                      */
/* ------------------------------------------------------------------ */

/*
 * Wake-on-low-battery is a feature, not an assumption: some platforms support it and some do not, which is why
 * the grant state is read rather than tried.
 */
static NTSTATUS
CbEnableWaitWake(_Inout_ PCB_STATE_BLOCK State)
{
    State->WaitWakeEnabled = (State->FeaturesGranted != 0) ? 1 : 0;
    (VOID)g_ValueWaitWake;
    (VOID)g_ValueFeaturesGranted;
    return State->WaitWakeEnabled ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

static NTSTATUS
CbWmiQuery(_Inout_ PCB_STATE_BLOCK State, _In_ ULONG BatteryId, _Out_ PULONG Remaining)
{
    if (BatteryId >= State->BatteryCount) {
        return STATUS_INVALID_PARAMETER;
    }
    State->WmiQueries++;
    *Remaining = State->Batteries[BatteryId].RemainingCapacity;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG batteryId = 0;
    ULONG remaining = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Cb, sizeof(g_Cb));
    KeInitializeSpinLock(&g_Cb.Lock);
    ExInitializeRundownProtection(&g_Cb.Rundown);
    g_Cb.CurrentTick = 1000;
    g_Cb.FeaturesGranted = 1;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BATTERY,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cb.Self = deviceObject;

    /* A 50 Wh pack at 80 percent, then an absurd reading that must be rejected. */
    (VOID)CbAddBattery(&g_Cb, &batteryId);
    (VOID)CbEvaluateMethod(&g_Cb, 0, 0, &remaining);   /* _BIF skeleton call */
    (VOID)CbUpdateBattery(&g_Cb, batteryId, 40000, 50000, 11400, 12000);
    (VOID)CbUpdateBattery(&g_Cb, batteryId, 90000, 50000, 11400, 12000);   /* more than the pack holds */
    (VOID)CbEnableWaitWake(&g_Cb);
    (VOID)CbWmiQuery(&g_Cb, batteryId, &remaining);

    /* The battc interface, the ACPI evaluation and the WMILIB registration are GAPs: batclass.h, acpiioct.h and
     * wmilib.h are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CbPassThrough;
    return STATUS_SUCCESS;
}
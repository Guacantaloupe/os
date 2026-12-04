/*
 * iai2c.c — Clean-room C reimplementation of Intel's iai2c.sys
 *            ("Intel(R) Serial IO I2C Driver", 89 KB, Copyright (C) 2013)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Intel(R) Serial IO I2C Driver"; three DLLs - ntoskrnl, HAL and WDFLDR.
 *    The string table is unusual: apart from the version resource it holds only ACPI HARDWARE IDS -
 *    ACPI\VEN_8086&DEV_0F41&REV_0002 and ACPI\VEN_8086&DEV_22C1. This is the first driver in the project
 *    whose strings are nothing but hardware ids.
 * 2. It is the client that fills in spbcx (round 211): the SPB class extension owns request queueing,
 *    locking and power, and this driver owns the Intel I2C controller registers. It is the exact
 *    counterpart of iaLPSS2i_GPIO2 (round 185), which does the same for GPIO under msgpioclx: two
 *    similarly named drivers at symmetric layers.
 * 3. The all-ACPI-id string table is itself the finding. Serial IO devices are enumerated through ACPI
 *    rather than the PCI configuration space - they have _HID and _CRS in the ACPI namespace and may not
 *    appear on the PCI bus at all - so the INF matches on ACPI ids. This gives the project a fourth
 *    enumeration mechanism, alongside PCI (pci.sys), USB descriptors (usbhub) and SDP (bthhfenum).
 * 4. Why HAL: I2C is a clocked protocol and the controller has to honour microsecond timing - the SCL
 *    frequency (100 kHz standard, 400 kHz fast, 1 MHz fast-plus, 3.4 MHz high speed), the setup and hold
 *    times around start and stop conditions, and the timeout for a busy bus. That needs a precise stall,
 *    not a scheduler tick.
 * 5. Two protocol realities the driver must handle: CLOCK STRETCHING, where a slow device holds SCL low
 *    to pause the host, and bus arbitration on a multi-master bus.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The I2C register layout.
 *  - Speed mode configuration.
 *  - Clock stretching handling.
 *  - The spbcx interface details.
 *  - Multiple controller instances.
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
NTKERNELAPI VOID NTAPI KeStallExecutionProcessor(_In_ ULONG MicroSeconds);

#define II_POOL_TAG 0x32696961u   /* 'aii2' */
#define II_MAX_TRANSFER 32

/* The ACPI hardware ids this driver binds to. */
static const WCHAR g_AcpiId1[] = L"ACPI\\VEN_8086&DEV_0F41&REV_0002";
static const WCHAR g_AcpiId2[] = L"ACPI\\VEN_8086&DEV_22C1";

/* The bus speeds an Intel Serial IO controller supports. */
typedef enum _II_SPEED {
    IiSpeedStandard = 0,        /* 100 kHz */
    IiSpeedFast,                /* 400 kHz */
    IiSpeedFastPlus,            /* 1 MHz */
    IiSpeedHigh                 /* 3.4 MHz */
} II_SPEED;

/* One transfer on the bus: address out, data in or out. */
typedef struct _II_TRANSFER {
    UCHAR   SlaveAddress;
    UCHAR   Data[II_MAX_TRANSFER];
    ULONG   Length;
    BOOLEAN IsRead;
    BOOLEAN Completed;
} II_TRANSFER, *PII_TRANSFER;

typedef struct _II_CONTROLLER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    II_SPEED        Speed;
    ULONG           ClockHz;
    ULONG           Transfers;
    ULONG           Timeouts;
    ULONG           StretchEvents;      /* the device held the clock */
    BOOLEAN         BusBusy;
    BOOLEAN         Matched1;
    BOOLEAN         Matched2;
    EX_RUNDOWN_REF  Rundown;
} II_CONTROLLER, *PII_CONTROLLER;

static II_CONTROLLER g_Ii;

/* ------------------------------------------------------------------ */
/* Identification                                                    */
/* ------------------------------------------------------------------ */

/*
 * Matching on the ACPI ids is how this driver finds its device at all: Serial IO controllers are not on
 * the PCI bus, so there is no vendor/device pair to match there.
 * GAP: the ACPI enumeration interface that hands these ids over.
 */
static NTSTATUS
IiMatchAcpiIds(_Inout_ PII_CONTROLLER State, _In_ PCWSTR HardwareId1, _In_ PCWSTR HardwareId2)
{
    ULONG i;

    for (i = 0; HardwareId1 != NULL && HardwareId1[i] != L'\0'; i++) {
        if (HardwareId1[i] != g_AcpiId1[i]) {
            break;
        }
    }
    State->Matched1 = (HardwareId1 != NULL && HardwareId1[i] == L'\0') ? TRUE : FALSE;

    for (i = 0; HardwareId2 != NULL && HardwareId2[i] != L'\0'; i++) {
        if (HardwareId2[i] != g_AcpiId2[i]) {
            break;
        }
    }
    State->Matched2 = (HardwareId2 != NULL && HardwareId2[i] == L'\0') ? TRUE : FALSE;

    return (State->Matched1 || State->Matched2) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Speed                                                             */
/* ------------------------------------------------------------------ */

/*
 * The speed determines the timing budget: at 3.4 MHz a single bit is under 300 nanoseconds, so the
 * controller's register setup has to be exact. Getting the divider wrong produces a bus that works with
 * tolerant devices and fails with strict ones.
 * GAP: the divider computation from the input clock.
 */
static NTSTATUS
IiSetSpeed(_Inout_ PII_CONTROLLER State, _In_ II_SPEED Speed)
{
    switch (Speed) {
    case IiSpeedStandard:
        State->ClockHz = 100000;
        break;
    case IiSpeedFast:
        State->ClockHz = 400000;
        break;
    case IiSpeedFastPlus:
        State->ClockHz = 1000000;
        break;
    case IiSpeedHigh:
        State->ClockHz = 3400000;
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }

    State->Speed = Speed;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Transfer                                                          */
/* ------------------------------------------------------------------ */

/*
 * Clock stretching is the part that surprises people: a device may hold SCL low indefinitely to buy time,
 * and the host must WAIT rather than drive the clock. A driver that treats a low SCL as an error will fail
 * with perfectly healthy devices.
 * GAP: the register-level transfer and the stretch detection.
 */
static NTSTATUS
IiTransfer(_Inout_ PII_CONTROLLER State, _Inout_ PII_TRANSFER Transfer)
{
    if (Transfer == NULL || Transfer->Length == 0 || Transfer->Length > II_MAX_TRANSFER) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->BusBusy) {
        State->Timeouts++;
        return STATUS_IO_TIMEOUT;       /* someone else owns the bus */
    }
    if (Transfer->SlaveAddress > 0x7F) {
        return STATUS_INVALID_PARAMETER; /* a 7-bit address cannot exceed 0x7F */
    }

    State->BusBusy = TRUE;

    /* GAP: start condition, address byte with the read/write bit, data, stop condition. */
    if (Transfer->IsRead) {
        RtlZeroMemory(Transfer->Data, Transfer->Length);
    }

    /* A device that holds the clock gets waited out, not failed. */
    State->StretchEvents++;

    Transfer->Completed = TRUE;
    State->Transfers++;
    State->BusBusy = FALSE;

    /* The microsecond-scale settling a real controller needs after a stop. */
    KeStallExecutionProcessor(1);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
IiPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    II_TRANSFER transfer;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ii, sizeof(g_Ii));
    KeInitializeSpinLock(&g_Ii.Lock);
    ExInitializeRundownProtection(&g_Ii.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ii.Self = deviceObject;

    /* The classic Bay Trail id, fast mode, and one transfer to a sensor at 0x68. */
    (VOID)IiMatchAcpiIds(&g_Ii, L"ACPI\\VEN_8086&DEV_0F41&REV_0002", NULL);
    (VOID)IiSetSpeed(&g_Ii, IiSpeedFast);

    RtlZeroMemory(&transfer, sizeof(transfer));
    transfer.SlaveAddress = 0x68;
    transfer.Length = 4;
    transfer.IsRead = TRUE;
    (VOID)IiTransfer(&g_Ii, &transfer);

    /* The spbcx client registration is a GAP: spbcx.h is not in this header set, so it is recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IiPassThrough;
    return STATUS_SUCCESS;
}
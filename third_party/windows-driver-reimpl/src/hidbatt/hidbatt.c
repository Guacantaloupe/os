/*
 * hidbatt.c — Clean-room C reimplementation of Microsoft's hidbatt.sys
 *              ("Hid Battery Driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Hid Battery Driver"; three DLLs - ntoskrnl, BATTC
 *    and HIDPARSE - and a string table containing nothing but the version
 *    resource. No configuration comes from strings.
 * 2. The two non-ntoskrnl imports define what this is:
 *      HIDPARSE - the descriptor interpreter, exactly as mouhid and kbdhid use
 *          it. The HID Battery System page declares fields for remaining
 *          capacity, full-charge capacity, design capacity, voltage, rate and the
 *          charging flags, and the descriptor says where each one sits.
 *      BATTC - the battery CLASS driver. hidbatt is its MINIDRIVER: it implements
 *          the Battery Mini-Class interface upward (query tag, query information,
 *          set information, query status) and reads the device downward.
 *    That is why the driver has no device name and no IOCTL surface of its own -
 *    the interface is entirely BATTC's.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The HID usage ids of the Battery System page fields.
 *  - The unit conversion (does the device report mWh, mAh or percent?).
 *  - Threshold event determination.
 *  - Representing several batteries per device.
 *  - Battery Mini-Class version differences.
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

#define HB_POOL_TAG 0x74626868u   /* 'hhbt' */
#define HB_MAX_REPORT 32

/*
 * The Battery System page fields, by role. The numeric usage ids are a gap; these
 * are the roles the conversion needs.
 */
typedef enum _HB_FIELD {
    HbFieldRemainingCapacity = 0,
    HbFieldFullChargeCapacity,
    HbFieldDesignCapacity,
    HbFieldVoltage,
    HbFieldRate,
    HbFieldCharging,
    HbFieldDischarging,
    HbFieldCount
} HB_FIELD;

/* Where each field sits in the report, as HIDPARSE reports it. */
typedef struct _HB_LAYOUT {
    ULONG   ReportLength;
    ULONG   Offset[HbFieldCount];
    ULONG   BitSize[HbFieldCount];
    BOOLEAN Absolute;                   /* almost always true for battery data */
} HB_LAYOUT, *PHB_LAYOUT;

/* What the battery class driver asks for. */
typedef struct _HB_STATUS {
    ULONG   RemainingCapacity;
    ULONG   FullChargeCapacity;
    ULONG   DesignCapacity;
    ULONG   Voltage;
    LONG    Rate;                       /* negative while discharging */
    BOOLEAN Charging;
    BOOLEAN Discharging;
    BOOLEAN Critical;
    BOOLEAN Low;
} HB_STATUS, *PHB_STATUS;

typedef struct _HB_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    IO_REMOVE_LOCK  RemoveLock;
    KSPIN_LOCK      Lock;
    HB_LAYOUT       Layout;
    HB_STATUS       Status;
    ULONG           LowThreshold;
    ULONG           CriticalThreshold;
    BOOLEAN         RegisteredWithBattc;
} HB_DEVICE, *PHB_DEVICE;

static HB_DEVICE g_Hb;

/* ------------------------------------------------------------------ */
/* Report decoding                                                   */
/* ------------------------------------------------------------------ */

/*
 * A battery report is a packed bit field: several values of different widths share
 * the same bytes, which is why the layout carries both an offset and a bit size.
 * GAP: the bit extraction across byte boundaries.
 */
static ULONG
HbReadField(_In_ const UCHAR *Report, _In_ ULONG Length, _In_ ULONG Offset,
            _In_ ULONG BitSize)
{
    ULONG value = 0;
    ULONG bytes;

    if (Report == NULL || Offset >= Length || BitSize == 0) {
        return 0;
    }

    /* Only whole-byte-aligned fields are decoded here; the general case is the
     * gap above. */
    bytes = (BitSize + 7) / 8;
    if (Offset + bytes > Length) {
        bytes = Length - Offset;
    }
    while (bytes > 0) {
        value = (value << 8) | Report[Offset + bytes - 1];
        bytes--;
    }
    return value;
}

static NTSTATUS
HbDecodeReport(_Inout_ PHB_DEVICE Device, _In_ const UCHAR *Report, _In_ ULONG Length)
{
    PHB_LAYOUT layout = &Device->Layout;
    PHB_STATUS status = &Device->Status;

    if (Report == NULL || Length < layout->ReportLength) {
        return STATUS_INVALID_PARAMETER;
    }

    status->RemainingCapacity =
        HbReadField(Report, Length, layout->Offset[HbFieldRemainingCapacity],
                    layout->BitSize[HbFieldRemainingCapacity]);
    status->FullChargeCapacity =
        HbReadField(Report, Length, layout->Offset[HbFieldFullChargeCapacity],
                    layout->BitSize[HbFieldFullChargeCapacity]);
    status->DesignCapacity =
        HbReadField(Report, Length, layout->Offset[HbFieldDesignCapacity],
                    layout->BitSize[HbFieldDesignCapacity]);
    status->Voltage =
        HbReadField(Report, Length, layout->Offset[HbFieldVoltage],
                    layout->BitSize[HbFieldVoltage]);

    /* Charging and discharging are flag bits: both zero means idle on AC. */
    status->Charging =
        HbReadField(Report, Length, layout->Offset[HbFieldCharging],
                    layout->BitSize[HbFieldCharging]) ? TRUE : FALSE;
    status->Discharging =
        HbReadField(Report, Length, layout->Offset[HbFieldDischarging],
                    layout->BitSize[HbFieldDischarging]) ? TRUE : FALSE;

    /* The thresholds are derived, not reported: a battery is "low" or "critical"
     * relative to its own full-charge capacity, which is why they are computed
     * here rather than read from the device. */
    if (status->FullChargeCapacity > 0) {
        status->Low = (status->RemainingCapacity <= Device->LowThreshold) ? TRUE : FALSE;
        status->Critical = (status->RemainingCapacity <= Device->CriticalThreshold) ? TRUE : FALSE;
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Battery Mini-Class interface                                      */
/* ------------------------------------------------------------------ */

/*
 * The callbacks BATTC expects. The driver does not define an interface, it fills
 * one in - the same relationship usbuhci has to USBPORT and a miniport has to
 * StorPort.
 * GAP: the exact structures and which version of the mini-class is implemented.
 */
static NTSTATUS
HbQueryInformation(_Inout_ PHB_DEVICE Device, _In_ ULONG InformationLevel,
                   _Out_ PVOID Buffer, _In_ ULONG BufferLength)
{
    if (Buffer == NULL || Device == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    /* GAP: the BATTERY_QUERY_INFORMATION levels and their structures. */
    switch (InformationLevel) {
    case 0:                             /* capacity family */
        if (BufferLength >= sizeof(HB_STATUS)) {
            RtlCopyMemory(Buffer, &Device->Status, sizeof(HB_STATUS));
            return STATUS_SUCCESS;
        }
        return STATUS_INVALID_PARAMETER;
    default:
        return STATUS_INVALID_PARAMETER;
    }
}

static NTSTATUS
HbQueryStatus(_Inout_ PHB_DEVICE Device, _Out_ PVOID Buffer, _In_ ULONG BufferLength)
{
    if (Buffer == NULL || BufferLength < sizeof(ULONG)) {
        return STATUS_INVALID_PARAMETER;
    }
    *(PULONG)Buffer = (Device->Status.Charging ? 0x2u : 0u) |
                      (Device->Status.Discharging ? 0x1u : 0u) |
                      (Device->Status.Critical ? 0x4u : 0u);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PHB_DEVICE device = (PHB_DEVICE)DeviceObject->DeviceExtension;

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    UCHAR report[HB_MAX_REPORT];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hb, sizeof(g_Hb));
    KeInitializeSpinLock(&g_Hb.Lock);
    IoInitializeRemoveLockEx(&g_Hb.RemoveLock, HB_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));

    /* A plausible HID battery layout: two-byte capacities, one-byte flags. */
    g_Hb.Layout.ReportLength = 8;
    g_Hb.Layout.Absolute = TRUE;
    g_Hb.Layout.BitSize[HbFieldRemainingCapacity] = 16;
    g_Hb.Layout.BitSize[HbFieldFullChargeCapacity] = 16;
    g_Hb.Layout.BitSize[HbFieldDesignCapacity] = 16;
    g_Hb.Layout.BitSize[HbFieldVoltage] = 8;
    g_Hb.Layout.BitSize[HbFieldCharging] = 1;
    g_Hb.Layout.BitSize[HbFieldDischarging] = 1;
    g_Hb.Layout.Offset[HbFieldRemainingCapacity] = 0;
    g_Hb.Layout.Offset[HbFieldFullChargeCapacity] = 2;
    g_Hb.Layout.Offset[HbFieldDesignCapacity] = 4;
    g_Hb.Layout.Offset[HbFieldVoltage] = 6;
    g_Hb.Layout.Offset[HbFieldCharging] = 7;
    g_Hb.Layout.Offset[HbFieldDischarging] = 7;

    /* Thresholds come from policy, not the device. */
    g_Hb.LowThreshold = 20;
    g_Hb.CriticalThreshold = 5;

    status = IoCreateDevice(DriverObject, sizeof(HB_DEVICE), NULL,
                            FILE_DEVICE_BATTERY, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hb.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Hb;

    RtlZeroMemory(report, sizeof(report));
    (VOID)HbDecodeReport(&g_Hb, report, sizeof(report));

    /* HIDPARSE supplies the descriptor interpreter that produces the layout above;
     * battc.h and hidpi.h are not in this header set, so the Battery Mini-Class
     * registration is recorded rather than stubbed. */
    (VOID)HbQueryInformation;
    (VOID)HbQueryStatus;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HbPassThrough;
    return STATUS_SUCCESS;
}
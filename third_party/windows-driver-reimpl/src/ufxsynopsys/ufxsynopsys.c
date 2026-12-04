/*
 * ufxsynopsys.c — Clean-room C reimplementation of Microsoft's ufxsynopsys.sys
 *                   ("UFX Synopsys Client Driver", 193 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "UFX Synopsys Client Driver"; three DLLs - ntoskrnl, WppRecorder and WDFLDR, so a KMDF driver. Its string
 *    table is twelve hardware id templates, six for PCI and six for ACPI.
 * 2. This fills one layer of the UFS stack here: ufs2stor at the storage class, storufs as the StorPort miniport, and beneath it either
 *    ufx01000 for the generic UFSHCI controller or this driver for a Synopsys DesignWare controller. Two implementations of one
 *    abstraction, the same shape as usbuhci, usbohci, usbehci and usbxhci.
 * 3. Why twelve templates and not six is the interesting part. A UFS controller may appear as a PCI device, a discrete chip or exposed
 *    over PCI, or as an ACPI device soldered into a SoC and described by firmware - and in mobile designs the ACPI path is the normal
 *    one. So the driver must match both enumerations.
 * 4. The formatting difference carries real information: PCI entries use %04X because a PCI id is numeric, while ACPI entries use %S
 *    because an ACPI _HID is a STRING and may be any text at all, such as QCOM2410. Two identification systems with different natures,
 *    recorded side by side in one driver's strings - the first time this project has both in one table.
 * 5. The IP-core angle explains why both drivers exist. Synopsys DesignWare is licensed to SoC vendors and integrated into their chips,
 *    so this driver covers not one vendor's controller but every vendor using that IP. Since that IP also conforms to UFSHCI, the two
 *    drivers overlap and the more specific hardware id wins. Standards and implementations of standards: UFS is the only case here with
 *    both a standard driver and an IP driver, because UFS lives mostly in mobile and embedded parts where IP cores outnumber discrete
 *    chips.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The UFSHCI register operations.
 *  - The UIC command set.
 *  - Command queue management.
 *  - Power mode transitions.
 *  - The UFX class extension interface.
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

#define UX_POOL_TAG 0x6e797378u   /* 'xysn' */
#define UX_MAX_DEVICES 4
#define UX_MAX_COMMANDS 8

/* Observed strings: the same device, two enumeration paths and two id natures. */
static const WCHAR g_IdPciVendor[] = L"UFXSYNOPSYS:PCI\\VEN_%04X";
static const WCHAR g_IdPciDevice[] = L"UFXSYNOPSYS:PCI\\VEN_%04X&DEV_%04X";
static const WCHAR g_IdPciRevision[] = L"UFXSYNOPSYS:PCI\\VEN_%04X&DEV_%04X&REV_%02X";
static const WCHAR g_IdPciSubsystem[] = L"UFXSYNOPSYS:PCI\\VEN_%04X&DEV_%04X&SUBSYS_%04X%04X";
static const WCHAR g_IdAcpiVendor[] = L"UFXSYNOPSYS:ACPI\\VEN_%S";
static const WCHAR g_IdAcpiDevice[] = L"UFXSYNOPSYS:ACPI\\VEN_%S&DEV_%S";
static const WCHAR g_IdAcpiRevision[] = L"UFXSYNOPSYS:ACPI\\VEN_%S&DEV_%S&REV_%S";
static const WCHAR g_ServiceName[] = L"UFXSYNOPSYS";

/* Which enumeration path found the controller. */
typedef enum _UX_BUS {
    UxBusPci = 0,                   /* a discrete chip, or exposed over PCI */
    UxBusAcpi                       /* soldered into a SoC, described by firmware */
} UX_BUS;

/* The UFS link power modes, which the driver cycles the link through. */
typedef enum _UX_POWER_MODE {
    UxPowerActive = 0,
    UxPowerSleep,
    UxPowerHibernate,
    UxPowerOff
} UX_POWER_MODE;

typedef struct _UX_COMMAND {
    ULONG   CommandId;
    ULONG   Opcode;
    ULONG   Outstanding;
    BOOLEAN DoorbellRung;
} UX_COMMAND, *PUX_COMMAND;

typedef struct _UX_DEVICE {
    ULONG           DeviceIndex;
    UX_BUS          Bus;
    ULONG           VendorId;       /* numeric on PCI */
    WCHAR           AcpiHid[16];    /* a string on ACPI, and it may be anything */
    ULONG           Revision;
    UX_POWER_MODE   PowerMode;
    UX_COMMAND      Commands[UX_MAX_COMMANDS];
    ULONG           CommandCount;
    ULONG           UicCommands;
    ULONG           Hibernations;
    BOOLEAN         Present;
} UX_DEVICE, *PUX_DEVICE;

typedef struct _UX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UX_DEVICE       Devices[UX_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           PciMatches;
    ULONG           AcpiMatches;
    ULONG           QueueFullEvents;
    EX_RUNDOWN_REF  Rundown;
} UX_STATE, *PUX_STATE;

static UX_STATE g_Ux;

/* ------------------------------------------------------------------ */
/* Discovery                                                         */
/* ------------------------------------------------------------------ */

/*
 * One hardware, two paths. On PCI the id is numeric and matched with %04X; on ACPI the _HID is a string and matched with %S, and it can
 * be any text at all. The driver therefore carries twelve templates rather than six.
 * GAP: the actual PnP id matching.
 */
static NTSTATUS
UxAddDevice(_Inout_ PUX_STATE State, _In_ UX_BUS Bus, _In_ ULONG VendorId,
            _In_ PCWSTR AcpiHid, _In_ ULONG Revision, _Out_ PULONG DeviceIndex)
{
    KIRQL irql;
    PUX_DEVICE device;
    ULONG i;
    ULONG j;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= UX_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceIndex = State->DeviceCount;
    device->Bus = Bus;
    device->VendorId = VendorId;
    device->Revision = Revision;
    device->PowerMode = UxPowerActive;
    device->Present = TRUE;

    if (Bus == UxBusPci) {
        State->PciMatches++;
    } else {
        State->AcpiMatches++;
        if (AcpiHid != NULL) {
            for (j = 0; j < 15 && AcpiHid[j] != L'\0'; j++) {
                device->AcpiHid[j] = AcpiHid[j];
            }
        }
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *DeviceIndex = device->DeviceIndex;

    for (i = 0; i < 1; i++) {
        (VOID)g_IdPciVendor;
        (VOID)g_IdPciDevice;
        (VOID)g_IdPciRevision;
        (VOID)g_IdPciSubsystem;
        (VOID)g_IdAcpiVendor;
        (VOID)g_IdAcpiDevice;
        (VOID)g_IdAcpiRevision;
        (VOID)g_ServiceName;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* UIC                                                               */
/* ------------------------------------------------------------------ */

/*
 * UIC is the host controller's own command channel to the device: link startup, power mode change, configuration. It is separate from
 * the data path, and every transaction depends on the link being in the right state first.
 * GAP: the UIC command registers and the response codes.
 */
static NTSTATUS
UxSendUic(_Inout_ PUX_STATE State, _In_ ULONG DeviceIndex, _In_ ULONG UicOpcode)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PUX_DEVICE device = &State->Devices[i];

        if (device->DeviceIndex != DeviceIndex || !device->Present) {
            continue;
        }
        /* The link must be active before any UIC command is meaningful. */
        if (device->PowerMode != UxPowerActive && UicOpcode != 0x16 /* DME_HIBERNATE_EXIT */) {
            return STATUS_UNSUCCESSFUL;
        }
        device->UicCommands++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Power                                                             */
/* ------------------------------------------------------------------ */

/*
 * UFS cycles the link between active, sleep and hibernate to save power - and hibernate drops the link entirely, so leaving it costs a
 * full link startup rather than a resume.
 */
static NTSTATUS
UxSetPowerMode(_Inout_ PUX_STATE State, _In_ ULONG DeviceIndex, _In_ UX_POWER_MODE Mode)
{
    ULONG i;

    if (Mode > UxPowerOff) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->DeviceCount; i++) {
        PUX_DEVICE device = &State->Devices[i];

        if (device->DeviceIndex != DeviceIndex) {
            continue;
        }
        if (Mode == UxPowerHibernate) {
            device->Hibernations++;
        }
        device->PowerMode = Mode;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS
UxSubmitCommand(_Inout_ PUX_STATE State, _In_ ULONG DeviceIndex, _In_ ULONG Opcode,
                _Out_ PULONG CommandId)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PUX_DEVICE device = &State->Devices[i];
        PUX_COMMAND command;

        if (device->DeviceIndex != DeviceIndex || !device->Present) {
            continue;
        }
        if (device->PowerMode != UxPowerActive) {
            return STATUS_UNSUCCESSFUL;     /* no link, no command */
        }
        if (device->CommandCount >= UX_MAX_COMMANDS) {
            State->QueueFullEvents++;
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        command = &device->Commands[device->CommandCount++];
        RtlZeroMemory(command, sizeof(*command));
        command->CommandId = device->CommandCount;
        command->Opcode = Opcode;
        command->Outstanding = 1;
        *CommandId = command->CommandId;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
UxRingDoorbell(_Inout_ PUX_STATE State, _In_ ULONG DeviceIndex, _In_ ULONG CommandId)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PUX_DEVICE device = &State->Devices[i];
        ULONG c;

        if (device->DeviceIndex != DeviceIndex) {
            continue;
        }
        for (c = 0; c < device->CommandCount; c++) {
            if (device->Commands[c].CommandId == CommandId) {
                /* The controller only sees the command once the doorbell is written. */
                device->Commands[c].DoorbellRung = TRUE;
                return;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG deviceIndex = 0;
    ULONG commandId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ux, sizeof(g_Ux));
    KeInitializeSpinLock(&g_Ux.Lock);
    ExInitializeRundownProtection(&g_Ux.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ux.Self = deviceObject;

    /* A SoC controller described by ACPI: link startup, one command rung through the doorbell, then hibernate. */
    (VOID)UxAddDevice(&g_Ux, UxBusAcpi, 0, L"QCOM2410", 0x20, &deviceIndex);
    (VOID)UxSendUic(&g_Ux, deviceIndex, 0x01 /* DME_LINKSTARTUP */);
    (VOID)UxSubmitCommand(&g_Ux, deviceIndex, 0x08 /* READ(10) */, &commandId);
    UxRingDoorbell(&g_Ux, deviceIndex, commandId);
    (VOID)UxSetPowerMode(&g_Ux, deviceIndex, UxPowerHibernate);
    (VOID)UxSendUic(&g_Ux, deviceIndex, 0x02);   /* refused: the link is hibernating */

    /* The UFSHCI registers, the UIC responses and the UFX class extension are GAPs: the UFS headers are not in this header set, so they
     * are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UxPassThrough;
    return STATUS_SUCCESS;
}
/*
 * usbstor.c — Clean-room C reimplementation of Microsoft's usbstor.sys
 *            ("USB Mass Storage Class Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Mass Storage Class Driver"; imports come from
 *    ntoskrnl, HAL, WMILIB and USBD.
 * 2. Mechanism, read from the string table plus the DLL set:
 *      \Registry\Machine\Software\Policies\Microsoft\Windows\
 *          EnhancedStorageDevices
 *          - enhanced-storage policy (devices with a trusted certificate).
 *      \Registry\Machine\System\CurrentControlSet\Control\
 *          StorageDevicePolicies + WriteProtect
 *          - policy-driven write protection, the enterprise switch.
 *      NonRemovable / DriverFlags
 *          - device property overrides (treat a stick as a fixed disk).
 *      EnableSelectiveSuspend - power management switch.
 *      MaximumTransferLength  - the bulk transfer bound.
 *      usbstor\%04x%04x       - per VID/PID compatibility key, the same idea as
 *          usbhub's usbflags.
 *      RootHubConnectedEnStorDevices - enhanced-storage enumeration on the root
 *          hub.
 *    USBD supplies the descriptor helpers; WMILIB publishes the device; HAL
 *    provides KeStallExecutionProcessor for the short settling delays of the
 *    bulk-only reset recovery.
 * 3. Skeleton-level: the SRB dispatch and the CBW/CSW state machine are gaps.
 *
 * Documented gaps (marked inline):
 *  - The CBW/CSW structures and the BOT state machine.
 *  - The SCSI command to bulk mapping (READ(10), WRITE(10), INQUIRY, ...).
 *  - The reset-recovery sequence.
 *  - The values behind usbstor\%04x%04x.
 *  - The enhanced-storage certificate validation.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_MEDIA_WRITE_PROTECTED
#define STATUS_MEDIA_WRITE_PROTECTED ((NTSTATUS)0xC00000A2L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define US_POOL_TAG 0x74537355u   /* 'UsSt' */

/* Observed strings. */
static const WCHAR g_EnhancedStoragePolicy[] =
    L"\\Registry\\Machine\\Software\\Policies\\Microsoft\\Windows\\EnhancedStorageDevices";
static const WCHAR g_StoragePolicies[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\StorageDevicePolicies";
static const WCHAR g_ValueWriteProtect[] = L"WriteProtect";
static const WCHAR g_ValueNonRemovable[] = L"NonRemovable";
static const WCHAR g_ValueDriverFlags[] = L"DriverFlags";
static const WCHAR g_ValueSelectiveSuspend[] = L"EnableSelectiveSuspend";
static const WCHAR g_ValueMaxTransfer[] = L"MaximumTransferLength";
static const WCHAR g_CompatKeyFormat[] = L"usbstor\\%04x%04x";

/* Bulk-Only Transport: a 31-byte command block wrapper, then the data phase,
 * then a 13-byte command status wrapper. The structures are RECONSTRUCTIONS. */
#define US_CBW_SIGNATURE 0x43425355u   /* 'USBC' */
#define US_CSW_SIGNATURE 0x53425355u   /* 'USBS' */
#define US_CBW_LENGTH 31
#define US_CSW_LENGTH 13

typedef struct _US_CBW {
    ULONG   Signature;          /* USBC */
    ULONG   Tag;
    ULONG   DataTransferLength;
    UCHAR   Flags;              /* bit 7: direction in */
    UCHAR   Lun;
    UCHAR   CbLength;
    UCHAR   Cb[16];             /* the SCSI command descriptor block */
} US_CBW, *PUS_CBW;

typedef struct _US_CSW {
    ULONG   Signature;          /* USBS */
    ULONG   Tag;
    ULONG   DataResidue;
    UCHAR   Status;
} US_CSW, *PUS_CSW;

typedef struct _US_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    KSPIN_LOCK      StateLock;
    ULONG           MaximumTransferLength;
    ULONG           TagCounter;
    BOOLEAN         WriteProtected;     /* StorageDevicePolicies\WriteProtect */
    BOOLEAN         NonRemovable;       /* NonRemovable override */
    BOOLEAN         SelectiveSuspend;
    BOOLEAN         EnhancedStorageAllowed;
} US_DEVICE, *PUS_DEVICE;

static US_DEVICE g_Us;

/* ------------------------------------------------------------------ */
/* Policy                                                            */
/* ------------------------------------------------------------------ */

/*
 * Write protection and the removable flag are POLICY, not hardware facts - an
 * enterprise can force a USB disk read-only without touching the device.
 */
static VOID
UsLoadPolicy(_Inout_ PUS_DEVICE Device)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    HANDLE key = NULL;

    /* Defaults: a removable, writable device. */
    Device->WriteProtected = FALSE;
    Device->NonRemovable = FALSE;
    Device->SelectiveSuspend = TRUE;
    Device->MaximumTransferLength = 0x10000;

    RtlInitUnicodeString(&keyName, (PWSTR)g_StoragePolicies);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attributes))) {
        /* GAP: ZwQueryValueKey on WriteProtect / NonRemovable / DriverFlags. */
        ZwClose(key);
    }

    /* GAP: EnhancedStorageDevices policy and the certificate check. */
    (VOID)g_EnhancedStoragePolicy;
    (VOID)g_ValueWriteProtect;
    (VOID)g_ValueNonRemovable;
    (VOID)g_ValueDriverFlags;
    (VOID)g_ValueSelectiveSuspend;
    (VOID)g_ValueMaxTransfer;
    (VOID)g_CompatKeyFormat;
}

/* ------------------------------------------------------------------ */
/* Bulk-Only Transport                                               */
/* ------------------------------------------------------------------ */

/*
 * Build the command block wrapper for one SCSI command.
 * GAP: the SCSI opcode table and the direction rules.
 */
static VOID
UsBuildCbw(_Inout_ PUS_DEVICE Device, _In_ PUS_CBW Cbw, _In_ const UCHAR *Cdb,
           _In_ ULONG CdbLength, _In_ ULONG TransferLength, _In_ BOOLEAN DataIn)
{
    RtlZeroMemory(Cbw, sizeof(*Cbw));
    Cbw->Signature = US_CBW_SIGNATURE;
    Cbw->Tag = InterlockedIncrement((PLONG)&Device->TagCounter);
    Cbw->DataTransferLength = TransferLength;
    Cbw->Flags = DataIn ? 0x80 : 0x00;
    Cbw->Lun = 0;
    Cbw->CbLength = (UCHAR)((CdbLength > sizeof(Cbw->Cb)) ? sizeof(Cbw->Cb) : CdbLength);
    RtlCopyMemory(Cbw->Cb, Cdb, Cbw->CbLength);
}

/* Validate the status wrapper the device returned; a mismatch means a stall and
 * the reset recovery path. */
static BOOLEAN
UsCheckCsw(_In_ PUS_DEVICE Device, _In_ const US_CSW *Csw, _In_ ULONG ExpectedTag)
{
    if (Csw->Signature != US_CSW_SIGNATURE) {
        return FALSE;
    }
    if (Csw->Tag != ExpectedTag) {
        return FALSE;
    }
    /* Status 0 = passed, 1 = failed, 2 = phase error (needs reset recovery). */
    if (Csw->Status == 2) {
        KeStallExecutionProcessor(1000);
        return FALSE;
    }
    UNREFERENCED_PARAMETER(Device);
    return Csw->Status == 0;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

/*
 * SRB dispatch: the original takes SCSI requests from the storage stack.
 * GAP: the SRB structure and the per-opcode handling.
 */
static NTSTATUS NTAPI
UsDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUS_DEVICE device = (PUS_DEVICE)DeviceObject->DeviceExtension;
    NTSTATUS status = STATUS_SUCCESS;

    /* A write to a policy-protected device fails before reaching the medium. */
    if (device->WriteProtected) {
        status = STATUS_MEDIA_WRITE_PROTECTED;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
UsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUS_DEVICE device = (PUS_DEVICE)DeviceObject->DeviceExtension;

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UsAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PUS_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(US_DEVICE), NULL,
                            FILE_DEVICE_MASS_STORAGE, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PUS_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    KeInitializeSpinLock(&device->StateLock);

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    UsLoadPolicy(device);
    deviceObject->Flags |= DO_DIRECT_IO;
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    (VOID)&UsBuildCbw;
    (VOID)&UsCheckCsw;
    (VOID)IoWMIRegistrationControl;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Us, sizeof(g_Us));

    DriverObject->DriverExtension->AddDevice = UsAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = UsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = UsDeviceControl;
    return STATUS_SUCCESS;
}
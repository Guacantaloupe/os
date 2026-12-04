/*
 * genpass.c — Clean-room C reimplementation of Microsoft's genpass.sys
 *             ("Generic pass-through driver" 10.0.26100.1150)
 *
 * Methodology: symbol-first (Microsoft public PDB) + import table + string table.
 * No Microsoft source or decompiler output used.
 * Evidence: ../../analysis/genpass_analysis.md
 *
 * What the driver is: the sibling of umpass.sys (the image still carries the
 * UTF-16 strings "umpass.sys" / "fumpass.sys" and a WPP control GUID named
 * ..._UmPass; both images have exactly the same .text size). It is a *generic
 * pass-through*: it implements no hardware behaviour of its own and instead
 * publishes a configurable set of device interfaces.
 *
 * The only informative import is the pair
 *
 *     RtlGUIDFromString           (ntoskrnl)
 *     InterfaceGUIDs              (UTF-16 string in the image)
 *
 * i.e. the driver reads an "InterfaceGUIDs" multi-string from its registry key,
 * parses each entry into a GUID and registers the corresponding device
 * interfaces so that clients can discover it.
 *
 * The public PDB contains only WPP and KMDF FxStub symbols, which matches the
 * "no business logic" reading: everything is framework plumbing.
 *
 * Documented gaps (marked inline):
 *  - Whether InterfaceGUIDs is read through WdfRegistryQuery or ZwQueryValueKey
 *    (no Zw import, so the WDF registry path is the likely one).
 *  - When the interfaces are published (AddDevice vs PrepareHardware).
 *  - The default action for unknown IOCTLs (forward vs reject).
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_OBJECT_NAME_NOT_FOUND
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034L)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define GP_POOL_TAG     0x50706755u   /* 'UgPp' */
#define GP_MAX_GUIDS    16
#define GP_VALUE_NAME   L"InterfaceGUIDs"

/* ------------------------------------------------------------------ */
/* Device context                                                      */
/* ------------------------------------------------------------------ */

typedef struct _GP_INTERFACE {
    UNICODE_STRING Name;
} GP_INTERFACE, *PGP_INTERFACE;

typedef struct _GP_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    ULONG           InterfaceCount;
    GP_INTERFACE    Interfaces[GP_MAX_GUIDS];
} GP_DEVICE, *PGP_DEVICE;

/* ------------------------------------------------------------------ */
/* InterfaceGUIDs -> published device interfaces                       */
/* ------------------------------------------------------------------ */

/* Query the "InterfaceGUIDs" REG_MULTI_SZ value from the driver's service key.
 * GAP: the original goes through the WDF registry object; the WDM form here
 * reads the service key directly. */
static NTSTATUS
GpQueryInterfaceGuids(_In_ PUNICODE_STRING RegistryPath, _Out_ PVOID *Buffer,
                      _Out_ PULONG Length)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING valueName;
    HANDLE key = NULL;
    UCHAR buffer[1024];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    ULONG resultLength = 0;
    NTSTATUS status;

    *Buffer = NULL;
    *Length = 0;

    InitializeObjectAttributes(&attributes, RegistryPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwOpenKey(&key, KEY_READ, &attributes);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlInitUnicodeString(&valueName, GP_VALUE_NAME);
    status = ZwQueryValueKey(key, &valueName, KeyValuePartialInformation,
                             info, sizeof(buffer), &resultLength);
    ZwClose(key);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (info->Type != REG_MULTI_SZ) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }

    *Buffer = ExAllocatePool2(POOL_FLAG_PAGED, info->DataLength, GP_POOL_TAG);
    if (*Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(*Buffer, info->Data, info->DataLength);
    *Length = info->DataLength;
    return STATUS_SUCCESS;
}

/* Parse the multi-string into GUIDs and publish one interface per entry
 * (RtlGUIDFromString is the import that pins this down). */
static VOID
GpPublishInterfaces(_In_ PGP_DEVICE Device, _In_ PCWSTR MultiString,
                    _In_ ULONG ByteLength)
{
    PCWSTR cursor = MultiString;
    PCWSTR end = (PCWSTR)((PUCHAR)MultiString + ByteLength);

    while (cursor < end && *cursor != L'\0' && Device->InterfaceCount < GP_MAX_GUIDS) {
        UNICODE_STRING text;
        GUID guid;

        text.Buffer = (PWSTR)cursor;
        text.Length = (USHORT)(wcslen(cursor) * sizeof(WCHAR));
        text.MaximumLength = text.Length;

        RtlZeroMemory(&guid, sizeof(guid));
        if (NT_SUCCESS(RtlGUIDFromString(&text, &guid))) {
            PGP_INTERFACE entry = &Device->Interfaces[Device->InterfaceCount];

            if (NT_SUCCESS(IoRegisterDeviceInterface(Device->Self, &guid, NULL,
                                                     &entry->Name))) {
                IoSetDeviceInterfaceState(&entry->Name, TRUE);
                Device->InterfaceCount++;
            }
        }
        cursor += text.Length / sizeof(WCHAR) + 1;
    }
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
GpCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* Pass-through: every other request is handed to the lower stack unchanged. */
static NTSTATUS NTAPI
GpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PGP_DEVICE device = (PGP_DEVICE)DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(device->LowerDevice, Irp);
}

static NTSTATUS NTAPI
GpPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PGP_DEVICE device = (PGP_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        ULONG i;

        for (i = 0; i < device->InterfaceCount; i++) {
            IoSetDeviceInterfaceState(&device->Interfaces[i].Name, FALSE);
            RtlFreeUnicodeString(&device->Interfaces[i].Name);
        }
        device->InterfaceCount = 0;

        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(device->LowerDevice, Irp);
        IoDetachDevice(device->LowerDevice);
        IoDeleteDevice(device->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(device->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

static PUNICODE_STRING g_RegistryPath;   /* kept for the interface query */

static NTSTATUS NTAPI
GpAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PGP_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(GP_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PGP_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Publish the configured interfaces (see GpPublishInterfaces). */
    if (g_RegistryPath != NULL && g_RegistryPath->Buffer != NULL) {
        PVOID guids = NULL;
        ULONG length = 0;

        if (NT_SUCCESS(GpQueryInterfaceGuids(g_RegistryPath, &guids, &length)) &&
            guids != NULL) {
            GpPublishInterfaces(device, (PCWSTR)guids, length);
            ExFreePoolWithTag(guids, GP_POOL_TAG);
        }
    }

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    /* Keep a copy of the service path: the interfaces are configured from the
     * driver's own registry key (InterfaceGUIDs). */
    static UNICODE_STRING registryPathCopy;
    static WCHAR registryPathBuffer[256];

    registryPathCopy.Length = 0;
    registryPathCopy.MaximumLength = sizeof(registryPathBuffer);
    registryPathCopy.Buffer = registryPathBuffer;
    if (RegistryPath != NULL && RegistryPath->Length < sizeof(registryPathBuffer)) {
        RtlCopyUnicodeString(&registryPathCopy, RegistryPath);
        g_RegistryPath = &registryPathCopy;
    }

    DriverObject->DriverExtension->AddDevice = GpAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = GpCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = GpCreateClose;
    DriverObject->MajorFunction[IRP_MJ_PNP] = GpPnpDispatch;
    /* Pure pass-through for everything else (GAP: the original may instead
     * reject unknown IOCTLs). */
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = GpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_READ] = GpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = GpPassThrough;
    return STATUS_SUCCESS;
}

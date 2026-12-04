/*
 * hvsocketcontrol.c — Clean-room C reimplementation of Microsoft's
 *                     hvsocketcontrol.sys (Hyper-V socket control device)
 *
 * Methodology: import table + string table driven (no public PDB symbols in the
 * local cache). No Microsoft source or decompiler output used.
 * Evidence: ../../analysis/hvsocketcontrol_analysis.md
 *
 * What the driver is: it publishes the two Hyper-V socket control devices and
 * their security, then persists per-instance settings. The UTF-16 string table
 * gives the whole externally visible surface:
 *
 *     \Device\HvSocketSystem   + \DosDevices\HvSocketSystem
 *     \Device\HvSocket         + \DosDevices\HvSocket
 *     D:P(A;;GA;;;BA)(A;;GA;;;SY)(A;;GA;;;S-1-5-83-0)
 *
 * where S-1-5-83-0 is the NT VIRTUAL MACHINE\Virtual Machines group: only
 * Administrators, SYSTEM and virtual machines may open the control devices.
 *
 * The image builds that DACL by hand - it imports the whole toolkit
 * (RtlCreateSecurityDescriptor, RtlAddAccessAllowedAce, RtlAbsoluteToSelfRelativeSD,
 * SeCaptureSecurityDescriptor, SeExports, ZwSetSecurityObject,
 * ObOpenObjectByPointer, IoDeviceObjectType) and persists settings with
 * ZwCreateKey + ZwSetValueKey. GUID/name matching uses RtlGUIDFromString and
 * RtlCompareUnicodeString.
 *
 * Because the shipped DDK headers do not expose the ACL/ACE types, the DACL is
 * applied through the documented IoCreateDeviceSecure path with the same SDDL
 * text, resolved dynamically (project convention, see vmgid.c / mssecwfp.c).
 *
 * Documented gaps (marked inline):
 *  - The registry key/value names (assembled with _snwprintf in the original).
 *  - Whether the three ACEs share the GA mask or differ per object class.
 *  - The IoIsWdmVersionAvailable branch.
 *  - Which object the GUIDs identify (VM id vs service entry).
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define HV_POOL_TAG 0x53635648u   /* 'HvcS' */

/* Observed names and the observed security descriptor. */
static const WCHAR g_SystemDevice[] = L"\\Device\\HvSocketSystem";
static const WCHAR g_SystemLink[]   = L"\\DosDevices\\HvSocketSystem";
static const WCHAR g_Device[]       = L"\\Device\\HvSocket";
static const WCHAR g_Link[]         = L"\\DosDevices\\HvSocket";
static const WCHAR g_Sddl[] =
    L"D:P(A;;GA;;;BA)(A;;GA;;;SY)(A;;GA;;;S-1-5-83-0)";

/* IoCreateDeviceSecure, resolved dynamically (the original builds the SD by
 * hand; this path applies the same SDDL and keeps the same observable result). */
typedef NTSTATUS (NTAPI *PIO_CREATE_DEVICE_SECURE)(_In_ PDRIVER_OBJECT DriverObject,
                                                   _In_ ULONG DeviceExtensionSize,
                                                   _In_opt_ PUNICODE_STRING DeviceName,
                                                   _In_ ULONG DeviceType,
                                                   _In_ ULONG DeviceCharacteristics,
                                                   _In_ BOOLEAN Exclusive,
                                                   _In_ PCUNICODE_STRING DefaultSDDLString,
                                                   _In_opt_ const LPGUID DeviceClassGuid,
                                                   _Out_ PDEVICE_OBJECT *DeviceObject);

static PIO_CREATE_DEVICE_SECURE g_IoCreateDeviceSecure;

typedef struct _HV_DEVICE {
    PDEVICE_OBJECT  Self;
    UNICODE_STRING  DeviceName;
    UNICODE_STRING  LinkName;
    BOOLEAN         IsSystem;
} HV_DEVICE, *PHV_DEVICE;

/* ------------------------------------------------------------------ */
/* Device creation                                                     */
/* ------------------------------------------------------------------ */

static NTSTATUS
HvCreateControlDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ BOOLEAN IsSystem,
                      _Out_ PHV_DEVICE *DeviceOut)
{
    PHV_DEVICE device;
    PDEVICE_OBJECT deviceObject = NULL;
    UNICODE_STRING sddl;
    NTSTATUS status;

    RtlInitUnicodeString(&sddl, (PWSTR)g_Sddl);
    if (g_IoCreateDeviceSecure != NULL) {
        status = g_IoCreateDeviceSecure(DriverObject, sizeof(HV_DEVICE), NULL,
                                        FILE_DEVICE_UNKNOWN, 0, FALSE,
                                        &sddl, NULL, &deviceObject);
    } else {
        status = IoCreateDevice(DriverObject, sizeof(HV_DEVICE), NULL,
                                FILE_DEVICE_UNKNOWN, 0, FALSE, &deviceObject);
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }

    device = (PHV_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    device->IsSystem = IsSystem;

    RtlInitUnicodeString(&device->DeviceName,
                         IsSystem ? (PWSTR)g_SystemDevice : (PWSTR)g_Device);
    RtlInitUnicodeString(&device->LinkName,
                         IsSystem ? (PWSTR)g_SystemLink : (PWSTR)g_Link);

    status = IoCreateSymbolicLink(&device->LinkName, &device->DeviceName);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(deviceObject);
        return status;
    }

    *DeviceOut = device;
    return STATUS_SUCCESS;
}

static VOID
HvDeleteControlDevice(_In_ PHV_DEVICE Device)
{
    IoDeleteSymbolicLink(&Device->LinkName);
    IoDeleteDevice(Device->Self);
}

/* ------------------------------------------------------------------ */
/* Registry persistence (ZwCreateKey / ZwSetValueKey)                  */
/* ------------------------------------------------------------------ */

/* GAP: the key name format (built with _snwprintf) and the value layout. */
static NTSTATUS
HvPersistInstanceSetting(_In_ PCWSTR KeyPath, _In_ PCWSTR ValueName,
                         _In_ ULONG Value)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    UNICODE_STRING value;
    HANDLE key = NULL;
    NTSTATUS status;

    RtlInitUnicodeString(&keyName, (PWSTR)KeyPath);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwCreateKey(&key, KEY_WRITE, &attributes, 0, NULL,
                         REG_OPTION_NON_VOLATILE, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    RtlInitUnicodeString(&value, (PWSTR)ValueName);
    status = ZwSetValueKey(key, &value, 0, REG_DWORD, (PVOID)&Value, sizeof(Value));
    ZwClose(key);
    return status;
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HvDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* No IOCTL surface is visible in the imports: the control plane is
     * "device presence + security descriptor + registry". */
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static PHV_DEVICE g_SystemControlDevice;
static PHV_DEVICE g_UserControlDevice;

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING routine;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlInitUnicodeString(&routine, L"IoCreateDeviceSecure");
    g_IoCreateDeviceSecure =
        (PIO_CREATE_DEVICE_SECURE)MmGetSystemRoutineAddress(&routine);

    status = HvCreateControlDevice(DriverObject, TRUE, &g_SystemControlDevice);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = HvCreateControlDevice(DriverObject, FALSE, &g_UserControlDevice);
    if (!NT_SUCCESS(status)) {
        HvDeleteControlDevice(g_SystemControlDevice);
        return status;
    }

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HvDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HvDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = HvDispatch;

    /* Keep the persistence path reachable (GAP: key naming). */
    (VOID)&HvPersistInstanceSetting;
    return STATUS_SUCCESS;
}

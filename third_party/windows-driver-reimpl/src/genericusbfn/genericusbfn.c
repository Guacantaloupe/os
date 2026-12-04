/*
 * genericusbfn.c — Clean-room C reimplementation of Microsoft's genericusbfn.sys
 *                  ("Generic USB Function Class Driver" 10.0.26100.4202)
 *
 * Methodology: symbol-first (Microsoft public PDB) + static disassembly + string
 * table. No Microsoft source or decompiler output used.
 * Evidence: ../../analysis/genericusbfn_analysis.md
 *
 * What the driver is: the generic USB *function* (device-side USB) class driver
 * skeleton built on the Ufx (USB Function class extension) library. The symbol
 * table spells the whole registration flow out:
 *
 *   UsbFnKmClassLibGetClassInformation
 *   UsbFnKmClassLibHelperCreateClassRegistrationObjectWithContext
 *   UsbFnKmClassLibHelperAllocatePipeMemoryForDeviceSpeed
 *   UsbFnKmClassLibRegisterClassDevice        (unregister: ...UnregisterClassDevice
 *                                              + ...PipeIdWdfMemoryDestroy)
 *
 * and it publishes a per-instance symbolic link built with RtlUnicodeStringPrintf
 * from the prefix "\DosDevices\GenericUsbFn_".
 *
 * Other recovered entry points: DriverEntry (0xb03c), OnDeviceAdd (0xa010),
 * OnDevicePrepareHardware (0xa2a0), OnDeviceCleanup (0x1e80),
 * OnIoDeviceControl (0x1ec0), AssignS0IdleSettings (0x1dc8).
 *
 * The image imports only ntoskrnl and WDFLDR - no WPP, no ETW, no HID/USB libs:
 * everything USB-function specific goes through the Ufx class extension.
 *
 * Documented gaps (marked inline):
 *  - The IOCTL set accepted by OnIoDeviceControl.
 *  - The Ufx class-registration structure and ClassInformation contents.
 *  - How OnDevicePrepareHardware derives the pipe/endpoint count.
 *  - The S0 idle timeout/depth passed to AssignS0IdleSettings.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define UF_POOL_TAG 0x6b6d7347u   /* 'Gsmk' (ours) */

/* Symbolic-link prefix observed in the UTF-16 string table. */
static const WCHAR g_LinkPrefix[] = L"\\DosDevices\\GenericUsbFn_";

#define UF_MAX_INSTANCE 16

/* ------------------------------------------------------------------ */
/* Ufx class-extension interface (declared locally; no ufx headers)     */
/* ------------------------------------------------------------------ */

/* GAP: real field layout of the Ufx class registration structures. The C model
 * keeps only what the recovered call graph shows: a class info query, a
 * registration object carrying a context, pipe memory sized by device speed,
 * and register/unregister calls. */
typedef struct _UF_CLASS_INFO {
    ULONG   Size;               /* sizeof */
    ULONG   Version;
    ULONG   PipeCount;          /* number of endpoints/pipes */
    ULONG   Reserved0c;
} UF_CLASS_INFO, *PUF_CLASS_INFO;

typedef struct _UF_REGISTRATION {
    PDEVICE_OBJECT  Device;     /* functional device object */
    PVOID           Context;    /* driver context attached to the object */
    PVOID           PipeMemory; /* allocated per device speed */
    ULONG           PipeCount;
    ULONG           Reserved;
} UF_REGISTRATION, *PUF_REGISTRATION;

/* Library entry points (UsbFnKmClassLib*, addresses from the PDB). */
typedef NTSTATUS (NTAPI *PUF_GET_CLASS_INFO)(_Out_ PUF_CLASS_INFO Info);
typedef NTSTATUS (NTAPI *PUF_CREATE_REGISTRATION)(_In_ PDEVICE_OBJECT Device,
                                                  _In_ PVOID Context,
                                                  _Out_ PUF_REGISTRATION *Registration);
typedef NTSTATUS (NTAPI *PUF_ALLOC_PIPE_MEMORY)(_In_ PUF_REGISTRATION Registration,
                                                _In_ ULONG DeviceSpeed);
typedef NTSTATUS (NTAPI *PUF_REGISTER_CLASS)(_In_ PUF_REGISTRATION Registration);
typedef NTSTATUS (NTAPI *PUF_UNREGISTER_CLASS)(_In_ PUF_REGISTRATION Registration);
typedef VOID     (NTAPI *PUF_DESTROY_PIPE_MEMORY)(_In_ PUF_REGISTRATION Registration);

/* GAP: resolved through the Ufx class-extension bind at run time. */
static PUF_GET_CLASS_INFO         g_GetClassInformation;      /* 0x2784 */
static PUF_CREATE_REGISTRATION    g_CreateRegistration;       /* 0x2adc */
static PUF_ALLOC_PIPE_MEMORY      g_AllocatePipeMemory;       /* 0x2940 */
static PUF_REGISTER_CLASS         g_RegisterClassDevice;      /* 0x2fec */
static PUF_UNREGISTER_CLASS       g_UnregisterClassDevice;    /* 0x32a4 */
static PUF_DESTROY_PIPE_MEMORY    g_DestroyPipeMemory;        /* 0x2d64 */

/* ------------------------------------------------------------------ */
/* Device context                                                      */
/* ------------------------------------------------------------------ */

typedef struct _UF_DEVICE {
    PDEVICE_OBJECT      Self;
    PDEVICE_OBJECT      LowerDevice;
    UNICODE_STRING      LinkName;       /* \DosDevices\GenericUsbFn_<id> */
    PUF_REGISTRATION    Registration;
    UF_CLASS_INFO       ClassInfo;
    ULONG               InstanceId;
} UF_DEVICE, *PUF_DEVICE;

/* ------------------------------------------------------------------ */
/* Symbolic link naming (RtlUnicodeStringPrintf 0x21a4)                 */
/* ------------------------------------------------------------------ */

/* RtlUnicodeStringPrintf is the API the original uses (0x21a4, "%wZ%d" with the
 * "\DosDevices\GenericUsbFn_" prefix and the instance id). The shipped DDK
 * headers do not declare it, so the same string is assembled by hand. */
static NTSTATUS
UfBuildLinkName(_Inout_ PUF_DEVICE Device, _In_ ULONG InstanceId)
{
    WCHAR buffer[0x80];
    ULONG length;
    ULONG i;
    WCHAR digits[12];
    ULONG digitCount = 0;
    ULONG value = InstanceId;

    RtlZeroMemory(buffer, sizeof(buffer));

    /* Copy the prefix without its terminating NUL. */
    length = 0;
    while (g_LinkPrefix[length] != L'\0' && length < (sizeof(buffer) / sizeof(WCHAR)) - 12) {
        buffer[length] = g_LinkPrefix[length];
        length++;
    }

    /* Append the decimal instance id (the "%d" of the original format). */
    do {
        digits[digitCount++] = (WCHAR)(L'0' + (value % 10));
        value /= 10;
    } while (value != 0 && digitCount < (sizeof(digits) / sizeof(digits[0])));

    for (i = 0; i < digitCount; i++) {
        buffer[length + i] = digits[digitCount - 1 - i];
    }
    length += digitCount;

    Device->LinkName.Length = (USHORT)(length * sizeof(WCHAR));
    Device->LinkName.MaximumLength = (USHORT)((length + 1) * sizeof(WCHAR));
    Device->LinkName.Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                     Device->LinkName.MaximumLength,
                                                     UF_POOL_TAG);
    if (Device->LinkName.Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(Device->LinkName.Buffer, buffer, Device->LinkName.Length);
    Device->LinkName.Buffer[length] = L'\0';
    Device->InstanceId = InstanceId;
    return STATUS_SUCCESS;
}
/* ------------------------------------------------------------------ */
/* Power policy (AssignS0IdleSettings 0x1dc8)                          */
/* ------------------------------------------------------------------ */

/* GAP: the idle timeout and the idle/power-required flags are not recovered;
 * the observed call shape targets WdfDeviceAssignS0IdleSettings. */
static NTSTATUS
AssignS0IdleSettings(_In_ PDEVICE_OBJECT DeviceObject)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Ufx registration (OnDevicePrepareHardware 0xa2a0)                    */
/* ------------------------------------------------------------------ */

static NTSTATUS
UfPrepareHardware(_Inout_ PUF_DEVICE Device)
{
    NTSTATUS status;

    /* Recovered order: class info -> registration object -> pipe memory sized
     * by device speed -> register. */
    if (g_GetClassInformation != NULL) {
        status = g_GetClassInformation(&Device->ClassInfo);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    } else {
        Device->ClassInfo.Size = sizeof(UF_CLASS_INFO);
        Device->ClassInfo.Version = 1;
        Device->ClassInfo.PipeCount = 0;     /* GAP: derived from INF/firmware */
    }

    if (g_CreateRegistration != NULL) {
        status = g_CreateRegistration(Device->Self, Device, &Device->Registration);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    if (Device->Registration != NULL) {
        if (g_AllocatePipeMemory != NULL) {
            /* GAP: the device speed comes from the Ufx device information. */
            status = g_AllocatePipeMemory(Device->Registration, 2 /* FullSpeed */);
            if (!NT_SUCCESS(status)) {
                return status;
            }
        }
        if (g_RegisterClassDevice != NULL) {
            return g_RegisterClassDevice(Device->Registration);
        }
    }
    return STATUS_SUCCESS;
}

static VOID
UfReleaseHardware(_Inout_ PUF_DEVICE Device)
{
    if (Device->Registration == NULL) {
        return;
    }
    if (g_UnregisterClassDevice != NULL) {
        (VOID)g_UnregisterClassDevice(Device->Registration);
    }
    if (g_DestroyPipeMemory != NULL) {
        g_DestroyPipeMemory(Device->Registration);
    }
    Device->Registration = NULL;
}

/* ------------------------------------------------------------------ */
/* I/O and cleanup                                                     */
/* ------------------------------------------------------------------ */

/* OnIoDeviceControl (0x1ec0). GAP: the accepted IOCTL set is not recovered;
 * anything other than the class-specific codes is rejected. */
static NTSTATUS
UfIoDeviceControl(_In_ PUF_DEVICE Device, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(stack);

    /* The image compares a large bound (0x3fffffff) against a length parameter,
     * so length validation exists; the code set itself is GAP. */
    status = STATUS_INVALID_DEVICE_REQUEST;

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* OnDeviceCleanup (0x1e80). */
static VOID
UfDeviceCleanup(_Inout_ PUF_DEVICE Device)
{
    UfReleaseHardware(Device);
    if (Device->LinkName.Buffer != NULL) {
        ExFreePoolWithTag(Device->LinkName.Buffer, UF_POOL_TAG);
        Device->LinkName.Buffer = NULL;
    }
}

/* ------------------------------------------------------------------ */
/* PnP / driver entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UfPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUF_DEVICE device = (PUF_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    switch (stack->MinorFunction) {
    case IRP_MN_START_DEVICE:
        status = UfPrepareHardware(device);
        if (!NT_SUCCESS(status)) {
            Irp->IoStatus.Status = status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return status;
        }
        break;

    case IRP_MN_REMOVE_DEVICE:
        UfDeviceCleanup(device);
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(device->LowerDevice, Irp);
        IoDetachDevice(device->LowerDevice);
        IoDeleteDevice(device->Self);
        return status;

    default:
        break;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(device->LowerDevice, Irp);
}

static NTSTATUS NTAPI
UfDeviceControlDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    return UfIoDeviceControl((PUF_DEVICE)DeviceObject->DeviceExtension, Irp);
}

/* OnDeviceAdd (0xa010): device, context, symbolic link, S0 idle policy. */
static NTSTATUS NTAPI
UfDeviceAdd(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PUF_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(UF_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PUF_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = UfBuildLinkName(device, 0);
    if (!NT_SUCCESS(status)) {
        IoDetachDevice(device->LowerDevice);
        IoDeleteDevice(deviceObject);
        return status;
    }
    (VOID)AssignS0IdleSettings(deviceObject);

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* GAP: the UsbFnKmClassLib* entry points and AssignS0IdleSettings are
     * resolved through the Ufx/KMDF class-extension bind in the original. */
    UNREFERENCED_PARAMETER(g_CreateRegistration);
    UNREFERENCED_PARAMETER(g_DestroyPipeMemory);

    DriverObject->DriverExtension->AddDevice = UfDeviceAdd;
    DriverObject->MajorFunction[IRP_MJ_PNP] = UfPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = UfDeviceControlDispatch;
    return STATUS_SUCCESS;
}

/*
 * wmiacpi.c — Clean-room C reimplementation of Microsoft's wmiacpi.sys
 *             (WMI ACPI driver, x64, analyzed from Windows 11 24H2/25H2
 *             shipping binary)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/wmiacpi_analysis.md
 *
 * What the driver is: the WMI-ACPI bridge. It attaches above the ACPI driver
 * and exposes ACPI control methods as WMI blocks/methods through WMILIB,
 * evaluating them by sending internal device ioctls down to ACPI.
 *
 * Verified behavior contract (all from disassembly):
 *  - DriverEntry: saves the registry path in a paged 'WmiA' pool buffer;
 *    CREATE/CLOSE/DEVICE_CONTROL share one handler (0x11b0); POWER=0x1400,
 *    PNP=0x8c60, SYSTEM_CONTROL=0x99c0, AddDevice=0x8010, Unload=0x9ac0.
 *  - AddDevice: IoCreateDevice(ext=0x120, type=0x22), KeInitializeMutex
 *    (ext+0xE0), remove lock (ext+0x28, 'WmiA'), attach to the ACPI stack,
 *    inherit DO_POWER_PAGABLE, and fills the WMILIB context at ext+0x48:
 *      +0x10 QueryWmiRegInfo     = 0x92d0
 *      +0x18 QueryWmiDataBlock   = 0x90f0
 *      +0x20 SetWmiDataBlock     = 0x97b0
 *      +0x28 SetWmiDataItem      = 0x9900
 *      +0x30 ExecuteWmiMethod    = 0x86c0
 *      +0x38 WmiFunctionControl  = 0x8820
 *    (GuidCount/GuidList zeroed here; populated at start.)
 *  - SYSTEM_CONTROL: remove-lock guarded; WmiSystemControl(&ext->0x48, dev,
 *    Irp, &disposition); disposition 0 -> done, 1 -> WmiCompleteRequest,
 *    otherwise skip stack and forward to the lower (ACPI) driver.
 *
 * Documented gaps (marked inline): the six WMI callback bodies (ACPI method
 * evaluation via IoBuildDeviceIoControlRequest + ExQueueWorkItem), the
 * CREATE/CLOSE/DEVCTL shared handler, PNP/POWER/Unload bodies, GUID list
 * population.
 */

#include <ddk/ntddk.h>
#include <ddk/wmilib.h>

#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif

#define WMIACPI_POOL_TAG  0x41696D57u   /* 'WmiA' observed */
#define WMIACPI_EXT_SIZE  0x120
#define WMIACPI_DEV_TYPE  0x00000022u

NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Observed extension layout (0x120 bytes). */
typedef struct _WMIACPI_EXTENSION {
    PDEVICE_OBJECT   LowerDevice;      /* +0x000 */
    PDEVICE_OBJECT   Pdo;              /* +0x008 */
    UCHAR            Pad010[0x18];
    IO_REMOVE_LOCK   RemoveLock;       /* +0x028 */
    WMILIB_CONTEXT   WmiLib;           /* +0x048 (callbacks at +0x58..0x80) */
    UCHAR            Pad088[0x58];
    KMUTEX           Mutex;            /* +0x0E0 */
    UCHAR            Pad100[0x20];
} WMIACPI_EXTENSION, *PWMIACPI_EXTENSION;

static UNICODE_STRING g_RegistryPath;   /* observed globals 0x5080/0x5088 */
static PVOID          g_RegistryPathBuffer;

/* ------------------------------------------------------------------ */
/* WMI callbacks (bodies GAP: ACPI method evaluation down the stack).  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WmiAcpiQueryRegInfo(_In_ PDEVICE_OBJECT DeviceObject,
                    _Inout_ PULONG RegFlags,
                    _Inout_ PUNICODE_STRING InstanceName,
                    _Out_ PUNICODE_STRING *RegistryPath,
                    _Inout_ PUNICODE_STRING MofResourceName,
                    _Out_ PDEVICE_OBJECT *Pdo)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(RegFlags);
    UNREFERENCED_PARAMETER(InstanceName);
    UNREFERENCED_PARAMETER(RegistryPath);
    UNREFERENCED_PARAMETER(MofResourceName);
    UNREFERENCED_PARAMETER(Pdo);
    /* GAP: 0x92d0 — returns the GUID registration info (populated at start). */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
WmiAcpiQueryDataBlock(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp,
                      _In_ ULONG GuidIndex, _In_ ULONG InstanceIndex,
                      _In_ ULONG InstanceCount,
                      _Out_ PULONG InstanceLengthArray,
                      _In_ ULONG BufferAvail, _Out_ PUCHAR Buffer)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(GuidIndex);
    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(InstanceCount);
    UNREFERENCED_PARAMETER(InstanceLengthArray);
    UNREFERENCED_PARAMETER(BufferAvail);
    UNREFERENCED_PARAMETER(Buffer);
    /* GAP: 0x90f0 — evaluates the ACPI method for the GUID instance. */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
WmiAcpiSetDataBlock(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp,
                    _In_ ULONG GuidIndex, _In_ ULONG InstanceIndex,
                    _In_ ULONG BufferSize, _In_ PUCHAR Buffer)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(GuidIndex);
    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(BufferSize);
    UNREFERENCED_PARAMETER(Buffer);
    /* GAP: 0x97b0. */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
WmiAcpiSetDataItem(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp,
                   _In_ ULONG GuidIndex, _In_ ULONG InstanceIndex,
                   _In_ ULONG DataItemId, _In_ ULONG BufferSize, _In_ PUCHAR Buffer)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(GuidIndex);
    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(DataItemId);
    UNREFERENCED_PARAMETER(BufferSize);
    UNREFERENCED_PARAMETER(Buffer);
    /* GAP: 0x9900. */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
WmiAcpiExecuteMethod(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp,
                     _In_ ULONG GuidIndex, _In_ ULONG InstanceIndex,
                     _In_ ULONG MethodId, _In_ ULONG InBufferSize,
                     _In_ ULONG OutBufferSize, _Inout_ PUCHAR Buffer)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(GuidIndex);
    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(MethodId);
    UNREFERENCED_PARAMETER(InBufferSize);
    UNREFERENCED_PARAMETER(OutBufferSize);
    UNREFERENCED_PARAMETER(Buffer);
    /* GAP: 0x86c0 — the ACPI _DSM-style method invocation down the stack. */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
WmiAcpiFunctionControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp,
                       _In_ ULONG GuidIndex, _In_ WMIENABLEDISABLECONTROL Function, _In_ BOOLEAN Enable)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(GuidIndex);
    UNREFERENCED_PARAMETER(Function);
    UNREFERENCED_PARAMETER(Enable);
    /* GAP: 0x8820. */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* SYSTEM_CONTROL (observed 0x99c0)                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WmiAcpiSystemControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWMIACPI_EXTENSION ext = (PWMIACPI_EXTENSION)DeviceObject->DeviceExtension;
    SYSCTL_IRP_DISPOSITION disposition;
    NTSTATUS status;

    status = IoAcquireRemoveLockEx(&ext->RemoveLock, Irp, "WmiAcpi", TRUE,
                                   sizeof(WMIACPI_EXTENSION));
    if (!NT_SUCCESS(status)) {
        return WmiCompleteRequest(DeviceObject, Irp, status, 0, IO_NO_INCREMENT);
    }

    status = WmiSystemControl(&ext->WmiLib, DeviceObject, Irp, &disposition);

    switch (disposition) {
    case IrpProcessed:                  /* 0: done (WmiSystemControl completed it) */
        break;
    case IrpNotCompleted:               /* 1: complete here */
        WmiCompleteRequest(DeviceObject, Irp, status, 0, IO_NO_INCREMENT);
        break;
    default:                            /* IrpNotWmi / IrpForward: to the ACPI driver */
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        break;
    }

    IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(WMIACPI_EXTENSION));
    return status;
}

/* ------------------------------------------------------------------ */
/* CREATE / CLOSE / DEVICE_CONTROL shared handler (observed 0x11b0, GAP) */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WmiAcpiCreateCloseIoctl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    /* GAP: 0x11b0 body not disassembled (simple completion expected). */
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* POWER / PNP (standard patterns; bodies GAP)                         */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WmiAcpiPower(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWMIACPI_EXTENSION ext = (PWMIACPI_EXTENSION)DeviceObject->DeviceExtension;
    NTSTATUS status;

    status = IoAcquireRemoveLockEx(&ext->RemoveLock, Irp, "WmiAcpi", TRUE,
                                   sizeof(WMIACPI_EXTENSION));
    if (!NT_SUCCESS(status)) {
        PoStartNextPowerIrp(Irp);
        Irp->IoStatus.Status = status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }
    /* GAP: 0x1400 body (power state tracking) not disassembled. */
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    status = PoCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(WMIACPI_EXTENSION));
    return status;
}

static NTSTATUS NTAPI
WmiAcpiPnp(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWMIACPI_EXTENSION ext = (PWMIACPI_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    status = IoAcquireRemoveLockEx(&ext->RemoveLock, Irp, "WmiAcpi", TRUE,
                                   sizeof(WMIACPI_EXTENSION));
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    /* GAP: 0x8c60 full state machine not disassembled; the standard
     * start/remove pattern is mirrored. */
    switch (sp->MinorFunction) {
    case IRP_MN_REMOVE_DEVICE:
        IoReleaseRemoveLockAndWaitEx(&ext->RemoveLock, Irp, sizeof(WMIACPI_EXTENSION));
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(DeviceObject);
        return status;
    default:
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(WMIACPI_EXTENSION));
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);
    }
}

/* ------------------------------------------------------------------ */
/* AddDevice (observed 0x8010)                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WmiAcpiAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT dev = NULL;
    PWMIACPI_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, WMIACPI_EXT_SIZE, NULL,
                            WMIACPI_DEV_TYPE, 0, FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PWMIACPI_EXTENSION)dev->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));

    KeInitializeMutex(&ext->Mutex, 0);
    IoInitializeRemoveLockEx(&ext->RemoveLock, WMIACPI_POOL_TAG, 0, 0,
                             sizeof(WMIACPI_EXTENSION));

    ext->Pdo = PhysicalDeviceObject;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(dev);
        return STATUS_UNSUCCESSFUL;
    }

    if (ext->LowerDevice->Flags & DO_POWER_PAGABLE) {
        dev->Flags |= DO_POWER_PAGABLE;
    }

    /* Observed WMILIB context fill (GuidCount/GuidList zeroed here). */
    ext->WmiLib.GuidCount = 0;
    ext->WmiLib.GuidList = NULL;
    ext->WmiLib.QueryWmiRegInfo = WmiAcpiQueryRegInfo;
    ext->WmiLib.QueryWmiDataBlock = WmiAcpiQueryDataBlock;
    ext->WmiLib.SetWmiDataBlock = WmiAcpiSetDataBlock;
    ext->WmiLib.SetWmiDataItem = WmiAcpiSetDataItem;
    ext->WmiLib.ExecuteWmiMethod = WmiAcpiExecuteMethod;
    ext->WmiLib.WmiFunctionControl = WmiAcpiFunctionControl;

    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Unload / DriverEntry                                                */
/* ------------------------------------------------------------------ */

static VOID NTAPI
WmiAcpiUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    /* GAP: 0x9ac0 body (frees g_RegistryPathBuffer) not disassembled. */
    if (g_RegistryPathBuffer != NULL) {
        ExFreePoolWithTag(g_RegistryPathBuffer, WMIACPI_POOL_TAG);
        g_RegistryPathBuffer = NULL;
    }
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    /* Observed: registry path saved into a paged 'WmiA' pool buffer. */
    g_RegistryPathBuffer = ExAllocatePool2(POOL_FLAG_PAGED,
                                           RegistryPath->Length + sizeof(WCHAR),
                                           WMIACPI_POOL_TAG);
    if (g_RegistryPathBuffer != NULL) {
        g_RegistryPath.Buffer = (PWCH)g_RegistryPathBuffer;
        g_RegistryPath.MaximumLength = (USHORT)(RegistryPath->Length + sizeof(WCHAR));
        RtlCopyUnicodeString(&g_RegistryPath, RegistryPath);
    }

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WmiAcpiCreateCloseIoctl;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WmiAcpiCreateCloseIoctl;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WmiAcpiCreateCloseIoctl;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = WmiAcpiSystemControl;
    DriverObject->MajorFunction[IRP_MJ_POWER] = WmiAcpiPower;
    DriverObject->MajorFunction[IRP_MJ_PNP] = WmiAcpiPnp;
    DriverObject->DriverExtension->AddDevice = WmiAcpiAddDevice;
    DriverObject->DriverUnload = WmiAcpiUnload;

    return STATUS_SUCCESS;
}

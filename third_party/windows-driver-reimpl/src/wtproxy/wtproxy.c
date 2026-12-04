/*
 * wtproxy.c — Clean-room C reimplementation of Microsoft's
 *             WindowsTrustedRTProxy.sys (x64, analyzed from Windows 11
 *             24H2/25H2 build 10.0.26100.4484)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/wtproxy_analysis.md
 *
 * What the driver is: the Windows Trusted Runtime service proxy. A boot-start
 * KMDF driver that, for each device it creates, derives a GUID from the
 * device-name basename (RtlGUIDFromString) and registers the device with the
 * Trusted Runtime through a function table provided by the WindowsTrustedRT
 * KMDF class extension. It also registers a (no-op) driver reinitialization
 * routine.
 *
 * Reproduced in plain WDM:
 *  - AddDevice creates the FDO; the PDO name is fetched via
 *    IoGetDeviceProperty(DevicePropertyPhysicalDeviceObjectName); the
 *    basename after the last '\' is converted with RtlGUIDFromString and
 *    handed to the Trusted-Runtime registration hook.
 *  - The registration hook mirrors the binary: a global function pointer +
 *    context (the original reads them from globals filled by the KMDF class
 *    binding). The class-extension channel itself is a documented GAP.
 *  - IoRegisterDriverReinitialization with a no-op routine, as observed.
 *
 * KMDF/FxStub boilerplate and CRT noise are omitted per project methodology.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif

/* Not declared by the MinGW DDK headers (project convention, see null.c). */
NTKERNELAPI NTSTATUS NTAPI RtlGUIDFromString(PUNICODE_STRING, GUID *);

/* Trusted Runtime registration function (observed 5-argument call shape).
 * GAP: in the original the pointer/context come from the WindowsTrustedRT
 * KMDF class-extension binding; there is no WDM channel for it. */
typedef NTSTATUS (NTAPI *TR_REGISTER_DEVICE)(PVOID Context, PVOID DeviceObject,
    GUID *DeviceGuid, ULONG Flags, PVOID *OutHandle);

static TR_REGISTER_DEVICE g_TrustedRtRegister;   /* observed [0x4328] */
static PVOID g_TrustedRtContext;                 /* observed [0x4350] */

static VOID NTAPI
WtProxyReinitialize(_In_ PDRIVER_OBJECT DriverObject, _In_opt_ PVOID Context,
                    _In_ ULONG Count)
{
    /* Observed: the registered reinitialization routine is a no-op stub. */
    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Count);
}

static NTSTATUS NTAPI
WtProxyCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
WtProxyPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PDEVICE_OBJECT lower = (PDEVICE_OBJECT)DeviceObject->DeviceExtension;

    if (IoGetCurrentIrpStackLocation(Irp)->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        NTSTATUS status;
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(lower, Irp);
        IoDetachDevice(lower);
        IoDeleteDevice(DeviceObject);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(lower, Irp);
}

static NTSTATUS NTAPI
WtProxyPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PDEVICE_OBJECT lower = (PDEVICE_OBJECT)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(lower, Irp);
}

/* Derive a GUID from the device-name basename and register the device with
 * the Trusted Runtime (observed EvtDriverDeviceAdd 0x7010). */
static NTSTATUS
WtProxyRegisterWithTrustedRt(_In_ PDEVICE_OBJECT DeviceObject,
                             _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    UCHAR nameBuf[0x200] = { 0 };
    ULONG resultLength = 0;
    UNICODE_STRING deviceName;
    UNICODE_STRING baseName;
    PCWSTR lastBackslash;
    GUID deviceGuid;
    PVOID outHandle = NULL;
    NTSTATUS status;

    /* Observed: device name string via a WDF name query; WDM uses the PDO
     * physical device object name (translation noted in the analysis). */
    status = IoGetDeviceProperty(PhysicalDeviceObject,
                                 DevicePropertyPhysicalDeviceObjectName,
                                 sizeof(nameBuf) - sizeof(WCHAR), nameBuf,
                                 &resultLength);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    deviceName.Buffer = (PWSTR)nameBuf;
    deviceName.Length = (USHORT)resultLength;
    deviceName.MaximumLength = (USHORT)(resultLength + sizeof(WCHAR));

    /* Observed: scan for the last '\' (stopping at the terminator). */
    lastBackslash = NULL;
    {
        ULONG i;
        for (i = 0; i < deviceName.Length / sizeof(WCHAR); i++) {
            if (deviceName.Buffer[i] == L'\0') {
                break;
            }
            if (deviceName.Buffer[i] == L'\\') {
                lastBackslash = &deviceName.Buffer[i];
            }
        }
    }
    if (lastBackslash == NULL) {
        return STATUS_INVALID_DEVICE_REQUEST;   /* observed 0xC0000182 */
    }

    baseName.Buffer = (PWSTR)(lastBackslash + 1);
    baseName.Length = (USHORT)(deviceName.Length -
        (USHORT)((baseName.Buffer - deviceName.Buffer) * sizeof(WCHAR)));
    baseName.MaximumLength = baseName.Length;

    status = RtlGUIDFromString(&baseName, &deviceGuid);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* GAP: the Trusted Runtime registration channel (WindowsTrustedRT class
     * extension). The call shape mirrors the original; without the class
     * binding the hook stays NULL and registration is skipped. */
    if (g_TrustedRtRegister != NULL) {
        status = g_TrustedRtRegister(g_TrustedRtContext, DeviceObject,
                                     &deviceGuid, 0, &outHandle);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
WtProxyAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT dev = NULL;
    PDEVICE_OBJECT *lower;
    NTSTATUS status;

    /* Observed device-init config {1, 0x200} (exact semantics GAP). */
    status = IoCreateDevice(DriverObject, sizeof(PDEVICE_OBJECT), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    lower = (PDEVICE_OBJECT *)dev->DeviceExtension;
    *lower = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (*lower == NULL) {
        IoDeleteDevice(dev);
        return STATUS_NO_SUCH_DEVICE;
    }

    dev->Flags &= ~DO_DEVICE_INITIALIZING;

    /* Observed: registration failure fails the device add. */
    return WtProxyRegisterWithTrustedRt(dev, PhysicalDeviceObject);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WtProxyCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WtProxyCreateClose;
    DriverObject->MajorFunction[IRP_MJ_PNP] = WtProxyPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = WtProxyPowerDispatch;
    DriverObject->DriverExtension->AddDevice = WtProxyAddDevice;

    /* Observed: no-op reinitialization routine registered after a successful
     * driver create (the binary checks a status; the MinGW header models
     * this API as void — noted, not checked). */
    IoRegisterDriverReinitialization(DriverObject, WtProxyReinitialize, NULL);

    return STATUS_SUCCESS;
}

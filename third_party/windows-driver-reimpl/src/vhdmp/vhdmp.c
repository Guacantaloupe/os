/*
 * vhdmp.c — Clean-room C reimplementation of Microsoft's vhdmp.sys
 *            ("VHD Miniport Driver" 10.0.26100.8875)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape, and an important misnomer: FileDescription says "VHD Miniport
 *    Driver" and the INF class is SCSIAdapter, but the image imports NO
 *    storport.sys. The ten StorPort miniports in this project all import it.
 *    Instead this driver builds its own StartIo queue with IoStartPacket /
 *    IoStartNextPacket / IoSetStartIoAttributes, i.e. the classic disk-driver
 *    shape sitting above classpnp.
 * 2. Mechanism, by family:
 *      The Power Framework, twelve entry points: PoFxRegisterDevice,
 *      PoFxStartDevicePowerManagement, PoFxActivateComponent/PoFxIdleComponent,
 *      PoFxCompleteIdleState/CompleteIdleCondition,
 *      PoFxCompleteDevicePowerNotRequired, PoFxCompleteDirectedPowerDown,
 *      PoFxReportDevicePoweredOn. Component-level power with Directed Power Down
 *      is a modern-driver marker.
 *      IoAllocateSfioStreamIdentifier / IoGetSfioStreamIdentifier
 *          - I/O carries a stream id, used for priority/QoS.
 *      IoGetRequestorProcess + KeStackAttachProcess
 *          - the backing VHD file belongs to some process, and file I/O has to
 *            run in that process context.
 *      RtlGetPersistedStateLocation - a persisted state location, so VHD
 *            metadata survives a reboot.
 *      RtlCheckPortableOperatingSystem / RtlIsStateSeparationEnabled - feature
 *            gates for portable OS and state separation.
 *    Strings reveal the hidden surface: \?\UNC and \??\UNC\ plus \Device\Srv2
 *    mean VHD files can live on an SMB share; the CT* values
 *    (CtMaxDirtyMemThresholdPercent, CtMinMasterBufferSize,
 *    CtMaxFlushBufferSize, CtLogPerfOpts) are the copy-tracking tuning knobs used
 *    by replication and backup; BlobCache is a metadata cache.
 * 3. Skeleton-level: 395 KB of .text - the largest target in this project.
 *
 * Documented gaps (marked inline):
 *  - VHD/VHDX format parsing (BAT, metadata regions).
 *  - The SCSI command dispatch table in StartIo.
 *  - The change-tracking bitmap and the dirty-page threshold algorithm.
 *  - UNC credential/redirection handling.
 *  - The PoFx component partition.
 */

#include <ddk/ntddk.h>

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

/* The twelve PoFx entry points are not in this header set; only the ones used
 * below are declared, with reconstructed shapes. */
NTKERNELAPI NTSTATUS NTAPI PoFxRegisterDevice(_In_ PDEVICE_OBJECT Pdo,
                                              _In_ PVOID DeviceContext,
                                              _Out_ PVOID *PoHandle);
NTKERNELAPI VOID NTAPI PoFxUnregisterDevice(_In_ PVOID PoHandle);
NTKERNELAPI VOID NTAPI PoFxStartDevicePowerManagement(_In_ PVOID PoHandle);
NTKERNELAPI VOID NTAPI PoFxActivateComponent(_In_ PVOID PoHandle, _In_ ULONG Component,
                                             _In_ ULONG Flags);
NTKERNELAPI VOID NTAPI PoFxIdleComponent(_In_ PVOID PoHandle, _In_ ULONG Component,
                                         _In_ ULONG Flags);
NTKERNELAPI VOID NTAPI PoFxSetDeviceIdleTimeout(_In_ PVOID PoHandle,
                                                _In_ LARGE_INTEGER IdleTimeout);
NTKERNELAPI PVOID NTAPI IoGetRequestorProcess(_In_ PIRP Irp);
NTKERNELAPI VOID NTAPI KeStackAttachProcess(_In_ PVOID Process, _Out_ PVOID ApcState);
NTKERNELAPI NTSTATUS NTAPI RtlGetPersistedStateLocation(_In_ PCWSTR SourceString,
                                                        _In_opt_ PVOID CustomLocation,
                                                        _In_opt_ PVOID DefaultLocation,
                                                        _In_ ULONG Flags,
                                                        _Out_ PVOID OutBuffer,
                                                        _In_ ULONG OutLength,
                                                        _Out_ PULONG OutLengthNeeded);


#define VH_POOL_TAG 0x644d6865u   /* 'ehMd' */

/* Observed strings. */
static const WCHAR g_CtDiagnosticsKey[] =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Virtualization\\Replication\\CTDiagnostics";
static const WCHAR g_ValueCtDirtyThreshold[] = L"CtMaxDirtyMemThresholdPercent";
static const WCHAR g_ValueCtMinMasterBuffer[] = L"CtMinMasterBufferSize";
static const WCHAR g_ValueCtMaxFlushBuffer[] = L"CtMaxFlushBufferSize";
static const WCHAR g_ValueCtLogPerfOpts[] = L"CtLogPerfOpts";
static const WCHAR g_UncPrefix[] = L"\\??\\UNC\\";
static const WCHAR g_Srv2Device[] = L"\\Device\\Srv2";
static const WCHAR g_BlobCache[] = L"BlobCache";

typedef struct _VH_CT_PARAMS {
    ULONG MaxDirtyMemThresholdPercent;
    ULONG MinMasterBufferSize;
    ULONG MaxFlushBufferSize;
} VH_CT_PARAMS, *PVH_CT_PARAMS;

typedef struct _VH_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    PVOID           PoHandle;               /* PoFxRegisterDevice */
    PVOID           StreamIdentifier;       /* SFIO */
    KSPIN_LOCK      StateLock;
    VH_CT_PARAMS    CopyTracking;
    BOOLEAN         BackingIsUnc;           /* \??\UNC path */
    BOOLEAN         PowerManaged;
} VH_DEVICE, *PVH_DEVICE;

static VH_DEVICE g_Vh;

/* ------------------------------------------------------------------ */
/* Copy-tracking parameters                                           */
/* ------------------------------------------------------------------ */

/*
 * The CT* values are the change-tracking tuning knobs: how much dirty memory the
 * tracker may hold, the floor for the master buffer and the ceiling for the flush
 * buffer.
 * GAP: the change-tracking bitmap and the dirty-page algorithm itself.
 */
static VOID
VhLoadCopyTracking(_Inout_ PVH_DEVICE Device)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    HANDLE key = NULL;

    /* Conservative defaults. */
    Device->CopyTracking.MaxDirtyMemThresholdPercent = 50;
    Device->CopyTracking.MinMasterBufferSize = 0x100000;
    Device->CopyTracking.MaxFlushBufferSize = 0x4000000;

    RtlInitUnicodeString(&keyName, (PWSTR)g_CtDiagnosticsKey);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attributes))) {
        /* GAP: ZwQueryValueKey for the four Ct* values. */
        ZwClose(key);
    }

    (VOID)g_ValueCtDirtyThreshold;
    (VOID)g_ValueCtMinMasterBuffer;
    (VOID)g_ValueCtMaxFlushBuffer;
    (VOID)g_ValueCtLogPerfOpts;
}

/* ------------------------------------------------------------------ */
/* Backing file location                                              */
/* ------------------------------------------------------------------ */

/*
 * A VHD can live on an SMB share, which is why the UNC prefix and the Srv2
 * device name are in the string table.
 * GAP: credential and redirection handling.
 */
static VOID
VhClassifyBackingPath(_Inout_ PVH_DEVICE Device, _In_ PCWSTR Path)
{
    ULONG i = 0;

    Device->BackingIsUnc = FALSE;
    if (Path == NULL) {
        return;
    }
    while (g_UncPrefix[i] != L'\0' && Path[i] != L'\0') {
        if (g_UncPrefix[i] != Path[i]) {
            return;
        }
        i++;
    }
    Device->BackingIsUnc = (g_UncPrefix[i] == L'\0');

    (VOID)g_Srv2Device;
    (VOID)g_BlobCache;
}

/* ------------------------------------------------------------------ */
/* StartIo                                                            */
/* ------------------------------------------------------------------ */

/*
 * Classic StartIo queue: one request at a time through the VHD format layer.
 * GAP: the SCSI opcode dispatch and the VHD/VHDX BAT lookups.
 */
static VOID
VhStartIo(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVH_DEVICE device = (PVH_DEVICE)DeviceObject->DeviceExtension;
    NTSTATUS status = STATUS_SUCCESS;

    /* A component-level power hold would be taken here in the original. */
    if (device->PoHandle != NULL) {
        PoFxActivateComponent(device->PoHandle, 0, 0);
    }

    /* GAP: translate the SCSI command into VHD sector I/O. */

    if (device->PoHandle != NULL) {
        PoFxIdleComponent(device->PoHandle, 0, 0);
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IoStartNextPacket(DeviceObject, FALSE);
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* ------------------------------------------------------------------ */
/* Power                                                              */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VhPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVH_DEVICE device = (PVH_DEVICE)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(device->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
VhAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PVH_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(VH_DEVICE), NULL,
                            FILE_DEVICE_DISK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PVH_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    KeInitializeSpinLock(&device->StateLock);

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    VhLoadCopyTracking(device);
    VhClassifyBackingPath(device, NULL);

    /* Component-level power management. */
    if (NT_SUCCESS(PoFxRegisterDevice(Pdo, device, &device->PoHandle))) {
        PoFxStartDevicePowerManagement(device->PoHandle);
        device->PowerManaged = TRUE;
    } else {
        device->PoHandle = NULL;
    }

    /* Stream identity for I/O priority. */
    IoSetStartIoAttributes(deviceObject, FALSE, FALSE);
    deviceObject->Flags |= DO_DIRECT_IO;
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    (VOID)&VhStartIo;
    (VOID)&VhPowerDispatch;
    (VOID)IoGetRequestorProcess;
    (VOID)KeStackAttachProcess;
    (VOID)RtlGetPersistedStateLocation;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vh, sizeof(g_Vh));

    DriverObject->DriverExtension->AddDevice = VhAddDevice;
    DriverObject->DriverStartIo = VhStartIo;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = VhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_POWER] = VhPowerDispatch;
    return STATUS_SUCCESS;
}
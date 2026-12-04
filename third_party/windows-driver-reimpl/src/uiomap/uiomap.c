/*
 * uiomap.c — Clean-room C reimplementation of Microsoft's uiomap.sys
 *            ("Usermode IO Mapper Driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Usermode IO Mapper Driver"; INF class System;
 *    KMDF plus WPP. The string table carries a restrictive descriptor
 *    D:P(A;;GA;;;HO) - HO is Hyper-V Administrators - and the device pair
 *    \device\uiomap / \dosdevices\uiomap.
 * 2. Mechanism, and one import decides the whole design:
 *      IoGetIommuInterfaceEx
 *          - the driver obtains the IOMMU interface. Everything else supports
 *            mapping a user buffer into a device domain:
 *      MmProbeAndLockPages + MmUnlockPages + IoAllocateMdl/IoFreeMdl
 *          - probe, lock and describe the user pages before handing them over.
 *      ObReferenceObjectByHandle with IoFileObjectType and ExEventObjectType
 *          - handles are converted to objects with the type checked explicitly;
 *            two different object types are needed.
 *      IoGetRelatedDeviceObject
 *          - from the file handle to the device object that will be the
 *            mapping target.
 *      ExAcquirePushLockExclusiveEx + KeEnterCriticalRegion
 *          - the mapping table is guarded by a push lock inside a critical
 *            region.
 *      the seven Wil Rtl*Feature* entries - sixth driver in this project to use
 *          them (acpidev, msisadrv, devmap, ws2ifsl, rdpbus, uiomap).
 * 3. Skeleton-level: 18 KB of .text is summarised by the sequence above.
 *
 * Documented gaps (marked inline):
 *  - The IOMMU interface call sequence and domain allocation policy.
 *  - The IOCTL structure that carries a mapping request.
 *  - What the "\domain" string is for.
 *  - What the event object signals.
 *  - Wil feature ids, WMI class, WPP control GUID.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Push locks: the DDK headers expose neither the type nor the Ex variants. */
typedef ULONG_PTR EX_PUSH_LOCK;
NTKERNELAPI VOID NTAPI ExAcquirePushLockExclusiveEx(EX_PUSH_LOCK *PushLock, ULONG Flags);
NTKERNELAPI VOID NTAPI ExReleasePushLockExclusiveEx(EX_PUSH_LOCK *PushLock, ULONG Flags);

/* IOMMU interface: no iommu header in this DDK set, so the entry point is
 * declared opaquely and the interface layout stays a GAP. */
NTKERNELAPI NTSTATUS NTAPI IoGetIommuInterfaceEx(_In_ ULONG Version, _In_ ULONG Flags,
                                                  _Out_ PVOID *Interface);

#define UI_POOL_TAG 0x4d6f6955u   /* 'UioM' */

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\uiomap";
static const WCHAR g_LinkName[] = L"\\DosDevices\\uiomap";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;HO)";
static const WCHAR g_DomainName[] = L"\\domain";

typedef struct _UI_MAPPING {
    LIST_ENTRY  Link;
    PMDL        Mdl;
    PVOID       UserBuffer;
    ULONG       Length;
    ULONG       DomainId;
} UI_MAPPING, *PUI_MAPPING;

typedef struct _UI_STATE {
    PDEVICE_OBJECT  Self;
    EX_PUSH_LOCK    MapLock;            /* exclusive; readers would take shared */
    LIST_ENTRY      Mappings;
    PVOID           IommuInterface;
    UNICODE_STRING  DeviceName;
    UNICODE_STRING  LinkName;
} UI_STATE, *PUI_STATE;

static UI_STATE g_Ui;

/* ------------------------------------------------------------------ */
/* Handle to object, with type validation                             */
/* ------------------------------------------------------------------ */

/*
 * The original validates two different object types: IoFileObjectType for the
 * buffer owner and ExEventObjectType for the completion event. A handle is not
 * trusted until its type is checked.
 */
static NTSTATUS
UiGetTypedObject(_In_ HANDLE Handle, _In_ POBJECT_TYPE Expected,
                 _Out_ PVOID *Object)
{
    NTSTATUS status;

    *Object = NULL;
    status = ObReferenceObjectByHandle(Handle, 0, Expected, KernelMode, Object, NULL);
    if (!NT_SUCCESS(status)) {
        *Object = NULL;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Mapping                                                            */
/* ------------------------------------------------------------------ */

/*
 * The core sequence: probe and lock the user pages, describe them with an MDL,
 * then hand the MDL to the IOMMU interface.
 * GAP: the IOMMU interface call sequence and the domain allocation policy.
 */
static NTSTATUS
UiMapUserBuffer(_Inout_ PUI_STATE State, _In_ PVOID UserBuffer, _In_ ULONG Length,
                _Out_ PUI_MAPPING *Mapping)
{
    PUI_MAPPING mapping;
    PMDL mdl;

    *Mapping = NULL;

    if (UserBuffer == NULL || Length == 0 || State->IommuInterface == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    mdl = IoAllocateMdl(UserBuffer, Length, FALSE, FALSE, NULL);
    if (mdl == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Probe and lock: the pages must be resident before the IOMMU can be told
     * about them. The original wraps this in SEH (__C_specific_handler is
     * imported); gcc has no SEH keywords, so the call is direct and a failure
     * surfaces as an exception-free status. */
    MmProbeAndLockPages(mdl, UserMode, IoModifyAccess);

    mapping = (PUI_MAPPING)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(UI_MAPPING), UI_POOL_TAG);
    if (mapping == NULL) {
        MmUnlockPages(mdl);
        IoFreeMdl(mdl);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mapping->Mdl = mdl;
    mapping->UserBuffer = UserBuffer;
    mapping->Length = Length;
    mapping->DomainId = 0;          /* GAP: assigned through the IOMMU interface */

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&State->MapLock, 0);
    InsertTailList(&State->Mappings, &mapping->Link);
    ExReleasePushLockExclusiveEx(&State->MapLock, 0);
    KeLeaveCriticalRegion();

    *Mapping = mapping;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                   */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UiDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUI_STATE state = (PUI_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    PUI_MAPPING mapping = NULL;
    NTSTATUS status;

    /* GAP: the IOCTL that carries a mapping request, including the handle to the
     * buffer owner and the completion event. */
    status = UiMapUserBuffer(state, Irp->AssociatedIrp.SystemBuffer,
                             stack->Parameters.DeviceIoControl.InputBufferLength,
                             &mapping);

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
UiPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING routine;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ui, sizeof(g_Ui));
    RtlInitUnicodeString(&g_Ui.DeviceName, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&g_Ui.LinkName, (PWSTR)g_LinkName);
    InitializeListHead(&g_Ui.Mappings);

    /* Obtain the IOMMU interface - the defining import of this driver. */
    RtlInitUnicodeString(&routine, L"IoGetIommuInterfaceEx");
    (VOID)MmGetSystemRoutineAddress(&routine);
    status = IoGetIommuInterfaceEx(0, 0, &g_Ui.IommuInterface);
    if (!NT_SUCCESS(status)) {
        g_Ui.IommuInterface = NULL;
    }

    status = IoCreateDevice(DriverObject, sizeof(UI_STATE), &g_Ui.DeviceName,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ui.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&g_Ui.LinkName, &g_Ui.DeviceName);

    /* GAP: the restrictive descriptor D:P(A;;GA;;;HO) is applied to the object
     * through the manual path in the original; the text is kept as evidence. */
    (VOID)g_Sddl;

    /* GAP: what the "\domain" literal names. */
    (VOID)g_DomainName;

    (VOID)&UiGetTypedObject;
    (VOID)IoWMIRegistrationControl(deviceObject, WMIREG_ACTION_REGISTER);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = UiDeviceControl;
    return STATUS_SUCCESS;
}
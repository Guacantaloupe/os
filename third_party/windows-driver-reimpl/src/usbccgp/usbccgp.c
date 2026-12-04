/*
 * usbccgp.c — Clean-room C reimplementation of Microsoft's usbccgp.sys
 *             ("USB Common Class Generic Parent Driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Common Class Generic Parent Driver"; four DLLs
 *    (ntoskrnl, WMILIB, USBD, WppRecorder). String table carries the interface
 *    GUID {6AA3BDAC-3C99-4BA3-B2CA-A751DB8B808D} and a family of UsbVerifier*
 *    switches.
 * 2. Mechanism:
 *      IoInvalidateDeviceRelations + IoInvalidateDeviceState
 *          - THE point of this driver: a composite device exposes one child PDO
 *            per interface, and the parent has to tell PnP to re-enumerate when
 *            the set changes.
 *      IoCsqInitialize + IoCsqInsertIrp + IoCsqRemoveNextIrp with the cancel
 *      spin lock pair
 *          - cancel-safe queuing for the long-pending interface reads.
 *      USBD_ParseConfigurationDescriptorEx / USBD_ParseDescriptors
 *          - split the configuration descriptor into interfaces.
 *      PoFxNotifySurprisePowerOn + PoDirectedDripsSetDeviceFlags
 *          - the modern power model, including Directed Drips (deep standby).
 *      WmiSystemControl + WmiCompleteRequest - WMI surface.
 *      in-stack queued spin locks, RtlRunOnceExecuteOnce - one-time init under a
 *      proper lock discipline.
 * 3. Skeleton-level: 84 KB of .text is summarised by parent/child plumbing.
 *
 * Documented gaps (marked inline):
 *  - The interface to child PDO mapping and the hardware id composition.
 *  - Whether the CSQ is per interface or shared.
 *  - The Directed Drips entry and exit conditions.
 *  - Where the UsbVerifier switches are consulted.
 *  - The WMI MOF class.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif
#ifndef FILE_DEVICE_USB
#define FILE_DEVICE_USB 0x00000022u
#endif
NTKERNELAPI VOID NTAPI PoFxNotifySurprisePowerOn(_In_ PDEVICE_OBJECT DeviceObject);
NTKERNELAPI NTSTATUS NTAPI PoDirectedDripsSetDeviceFlags(_In_ PDEVICE_OBJECT DeviceObject,
                                                         _In_ ULONG Flags);

/* USBD.SYS helpers (usbdlib.h is absent from this header set). */
NTKERNELAPI PVOID NTAPI USBD_ParseConfigurationDescriptorEx(_In_ PVOID ConfigurationDescriptor,
                                                            _In_ PVOID StartPosition,
                                                            _In_ LONG InterfaceNumber,
                                                            _In_ LONG AlternateSetting,
                                                            _In_ LONG InterfaceClass,
                                                            _In_ LONG InterfaceSubClass,
                                                            _In_ LONG InterfaceProtocol);
NTKERNELAPI PVOID NTAPI USBD_ParseDescriptors(_In_ PVOID ConfigurationDescriptor,
                                              _In_ ULONG TotalLength,
                                              _In_ PVOID StartPosition,
                                              _In_ LONG DescriptorType);

#define UC_POOL_TAG 0x43734255u   /* 'UsBC' */
#define UC_MAX_INTERFACES 16

/* The one GUID literal in the string table. */
static const GUID g_UsbccgpInterfaceGuid =
    { 0x6aa3bdac, 0x3c99, 0x4ba3, { 0xb2, 0xca, 0xa7, 0x51, 0xdb, 0x8b, 0x80, 0x8d } };

typedef struct _UC_CHILD {
    PDEVICE_OBJECT  Pdo;
    ULONG           InterfaceNumber;
    BOOLEAN         Present;
} UC_CHILD, *PUC_CHILD;

typedef struct _UC_PARENT {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    IO_REMOVE_LOCK  RemoveLock;
    KSPIN_LOCK      ChildLock;
    IO_CSQ          Csq;                    /* cancel-safe queue */
    LIST_ENTRY      PendingReads;
    UC_CHILD        Children[UC_MAX_INTERFACES];
    ULONG           ChildCount;
    UNICODE_STRING  InterfaceName;
    BOOLEAN         DripsEnabled;           /* PoDirectedDripsSetDeviceFlags */
} UC_PARENT, *PUC_PARENT;

static UC_PARENT g_Uc;

/* ------------------------------------------------------------------ */
/* Cancel-safe queue                                                  */
/* ------------------------------------------------------------------ */

static VOID UcCsqInsertIrp(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    PUC_PARENT parent = CONTAINING_RECORD(Csq, UC_PARENT, Csq);

    InsertTailList(&parent->PendingReads, &Irp->Tail.Overlay.ListEntry);
}

static VOID UcCsqRemoveIrp(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
}

static PIRP UcCsqPeekNextIrp(_In_ PIO_CSQ Csq, _In_opt_ PIRP Irp, _In_opt_ PVOID PeekContext)
{
    PUC_PARENT parent = CONTAINING_RECORD(Csq, UC_PARENT, Csq);
    PLIST_ENTRY entry;
    PIRP next = NULL;

    UNREFERENCED_PARAMETER(PeekContext);

    entry = (Irp == NULL) ? parent->PendingReads.Flink : ((PIRP)Irp)->Tail.Overlay.ListEntry.Flink;
    if (entry != &parent->PendingReads) {
        next = CONTAINING_RECORD(entry, IRP, Tail.Overlay.ListEntry);
    }
    return next;
}

static VOID UcCsqAcquireLock(_In_ PIO_CSQ Csq, _Out_ PKIRQL Irql)
{
    PUC_PARENT parent = CONTAINING_RECORD(Csq, UC_PARENT, Csq);

    KeAcquireSpinLock((PKSPIN_LOCK)&parent->ChildLock, Irql);
}

static VOID UcCsqReleaseLock(_In_ PIO_CSQ Csq, _In_ KIRQL Irql)
{
    PUC_PARENT parent = CONTAINING_RECORD(Csq, UC_PARENT, Csq);

    KeReleaseSpinLock((PKSPIN_LOCK)&parent->ChildLock, Irql);
}

static VOID UcCsqCompleteCanceledIrp(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);

    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* ------------------------------------------------------------------ */
/* Composite children                                                 */
/* ------------------------------------------------------------------ */

/*
 * One child PDO per interface. After adding or removing them the parent must
 * invalidate the device relations - that import is the heart of the driver.
 * GAP: the child hardware id composition.
 */
static NTSTATUS
UcAddChild(_Inout_ PUC_PARENT Parent, _In_ ULONG InterfaceNumber, _Out_ PUC_CHILD *Child)
{
    PDEVICE_OBJECT pdo = NULL;
    PUC_CHILD child;
    KIRQL irql;
    NTSTATUS status;

    status = IoCreateDevice(Parent->Self->DriverObject, 0, NULL,
                            FILE_DEVICE_UNKNOWN, 0, FALSE, &pdo);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    KeAcquireSpinLock(&Parent->ChildLock, &irql);
    if (Parent->ChildCount < UC_MAX_INTERFACES) {
        child = &Parent->Children[Parent->ChildCount];
        child->Pdo = pdo;
        child->InterfaceNumber = InterfaceNumber;
        child->Present = TRUE;
        Parent->ChildCount++;
    } else {
        KeReleaseSpinLock(&Parent->ChildLock, irql);
        IoDeleteDevice(pdo);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KeReleaseSpinLock(&Parent->ChildLock, irql);

    /* Tell PnP that the child set changed. */
    IoInvalidateDeviceRelations(Parent->Self, BusRelations);

    *Child = child;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* PnP                                                                */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UcPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUC_PARENT parent = (PUC_PARENT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    switch (stack->MinorFunction) {
    case IRP_MN_QUERY_DEVICE_RELATIONS:
        if (stack->Parameters.QueryDeviceRelations.Type == BusRelations) {
            PDEVICE_RELATIONS relations;
            ULONG size = FIELD_OFFSET(DEVICE_RELATIONS, Objects) +
                         parent->ChildCount * sizeof(PDEVICE_OBJECT);
            ULONG i;

            relations = (PDEVICE_RELATIONS)ExAllocatePool2(POOL_FLAG_NON_PAGED, size, UC_POOL_TAG);
            if (relations == NULL) {
                status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            relations->Count = 0;
            for (i = 0; i < parent->ChildCount; i++) {
                if (parent->Children[i].Present) {
                    relations->Objects[relations->Count++] = parent->Children[i].Pdo;
                    ObReferenceObject(parent->Children[i].Pdo);
                }
            }
            Irp->IoStatus.Information = (ULONG_PTR)relations;
        }
        break;

    case IRP_MN_REMOVE_DEVICE:
        IoReleaseRemoveLockAndWaitEx(&parent->RemoveLock, Irp, sizeof(IO_REMOVE_LOCK));
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(parent->LowerDevice, Irp);
        IoDetachDevice(parent->LowerDevice);
        IoDeleteDevice(parent->Self);
        return status;

    default:
        break;
    }

    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* Power                                                              */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UcPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUC_PARENT parent = (PUC_PARENT)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(parent->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* AddDevice / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UcAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PUC_PARENT parent;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(UC_PARENT), NULL,
                            FILE_DEVICE_USB, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    parent = (PUC_PARENT)deviceObject->DeviceExtension;
    RtlZeroMemory(parent, sizeof(*parent));
    parent->Self = deviceObject;
    InitializeListHead(&parent->PendingReads);
    IoInitializeRemoveLockEx(&parent->RemoveLock, UC_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));

    status = IoCsqInitialize(&parent->Csq, UcCsqInsertIrp, UcCsqRemoveIrp,
                             UcCsqPeekNextIrp, UcCsqAcquireLock, UcCsqReleaseLock,
                             UcCsqCompleteCanceledIrp);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(deviceObject);
        return status;
    }

    parent->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (parent->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Publish the interface so class drivers can find the composite parent. */
    (VOID)IoRegisterDeviceInterface(Pdo, &g_UsbccgpInterfaceGuid, NULL,
                                    &parent->InterfaceName);

    /* GAP: Directed Drips flags and the interface-to-child mapping. */
    parent->DripsEnabled = FALSE;
    (VOID)&UcAddChild;
    (VOID)USBD_ParseConfigurationDescriptorEx;
    (VOID)USBD_ParseDescriptors;
    (VOID)IoInvalidateDeviceState;
    (VOID)ProbeForRead;

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uc, sizeof(g_Uc));

    (VOID)PoFxNotifySurprisePowerOn;
    (VOID)PoDirectedDripsSetDeviceFlags;
    (VOID)IoWMIRegistrationControl;

    DriverObject->DriverExtension->AddDevice = UcAddDevice;
    DriverObject->MajorFunction[IRP_MJ_PNP] = UcPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = UcPowerDispatch;
    return STATUS_SUCCESS;
}
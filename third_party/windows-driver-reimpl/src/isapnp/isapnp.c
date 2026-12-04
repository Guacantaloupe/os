/*
 * isapnp.c — Clean-room C reimplementation of Microsoft's isapnp.sys
 *            ("PNP ISA Bus Driver" 10.0.26100.9974)
 *
 * Methodology: import-table driven (the .text is only 1706 bytes and the image
 * carries no public PDB symbols in the local cache). No Microsoft source or
 * decompiler output used. Evidence: ../../analysis/isapnp_analysis.md
 *
 * What the driver is: the ISA PnP root bus enumerator. Its 24 ntoskrnl imports
 * describe it completely:
 *
 *   - device/PDO stack:  IoCreateDevice, IoAttachDeviceToDeviceStack,
 *                        IoDetachDevice, IoDeleteDevice, IofCallDriver
 *   - configuration:     IoGetDeviceProperty, IoOpenDeviceRegistryKey,
 *                        ZwQueryValueKey, ZwClose
 *   - I/O port space:    RtlInitializeBitMap, RtlClearAllBits,
 *                        RtlFindClearBitsAndSet, RtlClearBits
 *   - power (WDM 1.0):   PoStartNextPowerIrp, PoRequestPowerIrp,
 *                        PoSetPowerState, PoCallDriver
 *   - sync:              KeInitializeEvent, KeSetEvent, KeWaitForSingleObject
 *   - misc:              HalDispatchTable, ExAllocatePool2, RtlInitUnicodeString
 *
 * The bitmap functions are the give-away: ISA devices need I/O port windows
 * carved out of the 64 KiB legacy port space, and that space is tracked as a
 * bitmap (one bit per port).
 *
 * Documented gaps (marked inline):
 *  - The registry key/value names and the ISA PnP CSD parsing.
 *  - What HalDispatchTable is used for.
 *  - The full power sub-state machine.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define ISA_POOL_TAG     0x6e507341u   /* 'AsPn' */
#define ISA_PORT_BITS    0x10000u      /* 64 KiB of legacy I/O port space */
#define ISA_MAX_DEVICES  16

/* ------------------------------------------------------------------ */
/* Port-space bitmap (Rtl*BitMap family)                               */
/* ------------------------------------------------------------------ */

typedef struct _ISA_BUS {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    KEVENT          SyncEvent;      /* KeInitializeEvent / KeSetEvent */
    RTL_BITMAP      PortMap;        /* one bit per I/O port */
    PULONG          PortMapBits;
    ULONG           DeviceCount;
    PDEVICE_OBJECT  Children[ISA_MAX_DEVICES];
} ISA_BUS, *PISA_BUS;

static NTSTATUS
IsaInitializePortSpace(_Inout_ PISA_BUS Bus)
{
    ULONG bytes = ISA_PORT_BITS / 8;

    Bus->PortMapBits = (PULONG)ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes, ISA_POOL_TAG);
    if (Bus->PortMapBits == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(Bus->PortMapBits, bytes);
    RtlInitializeBitMap(&Bus->PortMap, Bus->PortMapBits, ISA_PORT_BITS);
    RtlClearAllBits(&Bus->PortMap);
    return STATUS_SUCCESS;
}

/* Allocate a port window: RtlFindClearBitsAndSet returns the first clear run. */
static NTSTATUS __attribute__((unused))
IsaAllocatePorts(_Inout_ PISA_BUS Bus, _In_ ULONG Port, _In_ ULONG Count)
{
    ULONG index;

    if (Port + Count > ISA_PORT_BITS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    index = RtlFindClearBitsAndSet(&Bus->PortMap, Count, Port);
    if (index == 0xFFFFFFFFu) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

/* Release a window (RtlClearBits). */
static VOID
IsaFreePorts(_Inout_ PISA_BUS Bus, _In_ ULONG Port, _In_ ULONG Count)
{
    if (Port + Count <= ISA_PORT_BITS) {
        RtlClearBits(&Bus->PortMap, Port, Count);
    }
}

/* ------------------------------------------------------------------ */
/* PnP                                                                 */
/* ------------------------------------------------------------------ */

/* IRP_MN_QUERY_DEVICE_RELATIONS(BusRelations): hand out the child PDO list.
 * GAP: the enumeration input (ISA PnP CSD from the registry) is not recovered. */
static NTSTATUS
IsaQueryBusRelations(_In_ PISA_BUS Bus, _In_ PIRP Irp)
{
    PDEVICE_RELATIONS relations;
    ULONG count = Bus->DeviceCount;
    ULONG size = FIELD_OFFSET(DEVICE_RELATIONS, Objects) + count * sizeof(PDEVICE_OBJECT);
    ULONG i;

    relations = (PDEVICE_RELATIONS)ExAllocatePool2(POOL_FLAG_NON_PAGED, size, ISA_POOL_TAG);
    if (relations == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    relations->Count = count;
    for (i = 0; i < count; i++) {
        relations->Objects[i] = Bus->Children[i];
        ObReferenceObject(Bus->Children[i]);
    }
    Irp->IoStatus.Information = (ULONG_PTR)relations;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
IsaPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PISA_BUS bus = (PISA_BUS)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    switch (stack->MinorFunction) {
    case IRP_MN_QUERY_DEVICE_RELATIONS:
        if (stack->Parameters.QueryDeviceRelations.Type == BusRelations) {
            status = IsaQueryBusRelations(bus, Irp);
            if (NT_SUCCESS(status)) {
                IoSkipCurrentIrpStackLocation(Irp);
                (VOID)IofCallDriver(bus->LowerDevice, Irp);
                return status;
            }
            break;
        }
        break;

    case IRP_MN_REMOVE_DEVICE:
        IsaFreePorts(bus, 0, ISA_PORT_BITS);
        if (bus->PortMapBits != NULL) {
            ExFreePoolWithTag(bus->PortMapBits, ISA_POOL_TAG);
            bus->PortMapBits = NULL;
        }
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(bus->LowerDevice, Irp);
        IoDetachDevice(bus->LowerDevice);
        IoDeleteDevice(bus->Self);
        return status;

    default:
        break;
    }

    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* WDM 1.0 style power path (PoStartNextPowerIrp + PoCallDriver). */
static NTSTATUS NTAPI
IsaPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PISA_BUS bus = (PISA_BUS)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(bus->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
IsaAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PISA_BUS bus;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(ISA_BUS), NULL,
                            FILE_DEVICE_BUS_EXTENDER, FILE_DEVICE_SECURE_OPEN,
                            TRUE, &deviceObject);      /* exclusive bus FDO */
    if (!NT_SUCCESS(status)) {
        return status;
    }
    bus = (PISA_BUS)deviceObject->DeviceExtension;
    RtlZeroMemory(bus, sizeof(*bus));
    bus->Self = deviceObject;
    KeInitializeEvent(&bus->SyncEvent, NotificationEvent, FALSE);

    bus->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (bus->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = IsaInitializePortSpace(bus);
    if (!NT_SUCCESS(status)) {
        IoDetachDevice(bus->LowerDevice);
        IoDeleteDevice(deviceObject);
        return status;
    }

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* GAP: the device list comes from IoOpenDeviceRegistryKey + ZwQueryValueKey
     * (ISA PnP CSD); HalDispatchTable is referenced somewhere in that path. */
    DriverObject->DriverExtension->AddDevice = IsaAddDevice;
    DriverObject->MajorFunction[IRP_MJ_PNP] = IsaPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = IsaPowerDispatch;
    return STATUS_SUCCESS;
}
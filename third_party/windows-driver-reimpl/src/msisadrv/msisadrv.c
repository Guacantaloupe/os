/*
 * msisadrv.c — Clean-room C reimplementation of Microsoft's msisadrv.sys
 *              ("ISA Driver" 10.0.26100.9974)
 *
 * Methodology: import-table driven. No Microsoft source or decompiler output.
 * Evidence: ../../analysis/msisadrv_analysis.md
 *
 * What the driver is: the KMDF ISA bus driver. Its 23 ntoskrnl imports fall into
 * exactly three groups:
 *
 *   1. ISA I/O port space - the Rtl*BitMap family (one bit per port, 64 KiB):
 *      RtlInitializeBitMap, RtlClearAllBits, RtlFindClearBitsAndSet, RtlClearBits
 *      (identical to isapnp.sys)
 *   2. Wil feature management - the full nine-function Rtl*Feature* set:
 *      RtlRegisterFeatureUsageProvider / ...Unregister...,
 *      RtlArmFeatureUsageProviderFlushNotification, RtlRecordFeatureUsage,
 *      RtlNotifyFeatureUsage, RtlQueryFeatureConfiguration,
 *      RtlQueryFeatureConfigurationChangeStamp,
 *      RtlRegisterFeatureConfigurationChangeNotification / ...Unregister...
 *      (the same framework acpidev.sys uses - methodology item 20)
 *   3. plumbing - HalDispatchTable, KeEnter/LeaveCriticalRegion,
 *      KeInitializeEvent/KeSetEvent/KeWaitForSingleObject, DbgPrintEx,
 *      RtlCopyUnicodeString, ExAllocatePool2
 *
 * Documented gaps (marked inline):
 *  - The Wil descriptor table contents / feature ids (filled at run time in the
 *    original, exactly as in acpidev.sys).
 *  - The port-window reservation policy (whether low ports are pre-reserved).
 *  - What HalDispatchTable is used for.
 *  - The KMDF queue/PNP callback split.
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

/* Wil feature management: the Rtl*Feature* family is absent from the shipped
 * DDK headers; declared here with the shapes observed at the call sites. */
NTKERNELAPI NTSTATUS NTAPI RtlRegisterFeatureUsageProvider(PVOID Provider, PVOID Context);
NTKERNELAPI NTSTATUS NTAPI RtlUnregisterFeatureUsageProvider(PVOID Provider);
NTKERNELAPI NTSTATUS NTAPI RtlRecordFeatureUsage(PVOID Provider, ULONG FeatureId);
NTKERNELAPI NTSTATUS NTAPI RtlNotifyFeatureUsage(PVOID Provider);
NTKERNELAPI NTSTATUS NTAPI RtlQueryFeatureConfiguration(ULONG FeatureId, PVOID Configuration,
                                                        PVOID State);
NTKERNELAPI ULONGLONG NTAPI RtlQueryFeatureConfigurationChangeStamp(VOID);
NTKERNELAPI NTSTATUS NTAPI RtlRegisterFeatureConfigurationChangeNotification(PVOID Callback,
                                                                             PVOID Context,
                                                                             PVOID Registration);
NTKERNELAPI NTSTATUS NTAPI RtlUnregisterFeatureConfigurationChangeNotification(PVOID Registration);
NTKERNELAPI NTSTATUS NTAPI RtlArmFeatureUsageProviderFlushNotification(PVOID Provider);

#define ISA_POOL_TAG     0x4153694du   /* 'MiSA' */
#define ISA_PORT_BITS    0x10000u

/* ------------------------------------------------------------------ */
/* Wil feature provider (structure replica; table filled at run time)   */
/* ------------------------------------------------------------------ */

typedef struct _ISA_FEATURE_DESCRIPTOR {
    PULONG      State;          /* +0x00 - zero in the image, filled at run time */
    UCHAR       Reserved04[0x14];
    ULONG       FeatureId;      /* +0x18 */
    UCHAR       Primary;        /* +0x1c */
    UCHAR       Secondary;      /* +0x1d */
    UCHAR       Tertiary;       /* +0x1e */
    UCHAR       Reserved1f;
    UCHAR       Reserved20[0x10];   /* 0x38 bytes per descriptor */
} ISA_FEATURE_DESCRIPTOR, *PISA_FEATURE_DESCRIPTOR;

typedef char ISA_FEATURE_SIZE_CHECK[(sizeof(ISA_FEATURE_DESCRIPTOR) == 0x38) ? 1 : -1];

#define ISA_FEATURE_COUNT 4

static ISA_FEATURE_DESCRIPTOR g_FeatureTable[ISA_FEATURE_COUNT];
static PVOID g_FeatureUsageProvider;
static PVOID g_FeatureChangeRegistration;

static NTSTATUS
IsaFeatureProviderInit(VOID)
{
    NTSTATUS status;

    /* GAP: the descriptor table is all-zero in the image (filled at run time,
     * exactly like acpidev.sys); only the structure is reproduced. */
    RtlZeroMemory(g_FeatureTable, sizeof(g_FeatureTable));

    status = RtlRegisterFeatureUsageProvider(&g_FeatureUsageProvider, g_FeatureTable);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    (VOID)RtlArmFeatureUsageProviderFlushNotification(&g_FeatureUsageProvider);
    (VOID)RtlRegisterFeatureConfigurationChangeNotification(NULL, g_FeatureTable,
                                                            &g_FeatureChangeRegistration);
    return STATUS_SUCCESS;
}

static VOID
IsaFeatureProviderTeardown(VOID)
{
    if (g_FeatureChangeRegistration != NULL) {
        (VOID)RtlUnregisterFeatureConfigurationChangeNotification(&g_FeatureChangeRegistration);
        g_FeatureChangeRegistration = NULL;
    }
    if (g_FeatureUsageProvider != NULL) {
        (VOID)RtlUnregisterFeatureUsageProvider(&g_FeatureUsageProvider);
        g_FeatureUsageProvider = NULL;
    }
}

/* ------------------------------------------------------------------ */
/* I/O port space                                                      */
/* ------------------------------------------------------------------ */

typedef struct _ISA_BUS {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    KEVENT          SyncEvent;
    RTL_BITMAP      PortMap;
    PULONG          PortMapBits;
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

/* Allocate/release a port window under KeEnterCriticalRegion, as the imports
 * suggest (KeEnterCriticalRegion / KeLeaveCriticalRegion around the bitmap
 * updates). */
static NTSTATUS __attribute__((unused))
IsaAllocatePorts(_Inout_ PISA_BUS Bus, _In_ ULONG Port, _In_ ULONG Count)
{
    ULONG index;

    if (Port + Count > ISA_PORT_BITS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KeEnterCriticalRegion();
    index = RtlFindClearBitsAndSet(&Bus->PortMap, Count, Port);
    KeLeaveCriticalRegion();
    return (index == 0xFFFFFFFFu) ? STATUS_INSUFFICIENT_RESOURCES : STATUS_SUCCESS;
}

static VOID
IsaFreePorts(_Inout_ PISA_BUS Bus, _In_ ULONG Port, _In_ ULONG Count)
{
    if (Port + Count <= ISA_PORT_BITS) {
        KeEnterCriticalRegion();
        RtlClearBits(&Bus->PortMap, Port, Count);
        KeLeaveCriticalRegion();
    }
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
IsaPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PISA_BUS bus = (PISA_BUS)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        IsaFreePorts(bus, 0, ISA_PORT_BITS);
        if (bus->PortMapBits != NULL) {
            ExFreePoolWithTag(bus->PortMapBits, ISA_POOL_TAG);
            bus->PortMapBits = NULL;
        }
        IsaFeatureProviderTeardown();
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(bus->LowerDevice, Irp);
        IoDetachDevice(bus->LowerDevice);
        IoDeleteDevice(bus->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(bus->LowerDevice, Irp);
}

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
                            TRUE, &deviceObject);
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

    (VOID)IsaFeatureProviderInit();     /* Wil: usage provider + change notify */

    DriverObject->DriverExtension->AddDevice = IsaAddDevice;
    DriverObject->MajorFunction[IRP_MJ_PNP] = IsaPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = IsaPowerDispatch;
    return STATUS_SUCCESS;
}
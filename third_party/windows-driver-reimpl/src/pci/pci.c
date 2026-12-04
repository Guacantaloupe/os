/*
 * pci.c — Clean-room C reimplementation of Microsoft's pci.sys
 *           ("NT Plug and Play PCI Enumerator" 10.0.26100.6899)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NT Plug and Play PCI Enumerator"; INF pci.inf,
 *    class System. 295 imports across six DLLs: ntoskrnl (274), HAL (6),
 *    PSHED (2), WppRecorder (7), ext-ms-win-ntos-ksr (6). .text is 212519 bytes
 *    with a further 233505 bytes of paginated code.
 * 2. Mechanism, ten families - the interesting ones being:
 *      configuration space - HalGetBusDataByOffset / HalSetBusDataByOffset /
 *          HalTranslateBusAddress / MmMapIoSpaceEx.
 *      resource arbitration - the same Rtl*Range interval maths ACPI uses, plus
 *          the Res...AllocationOrder/BiosConfig/IoNotRequired policy values.
 *      WHEA + PSHED - WheaAddErrorSource / WheaConfigureErrorSource /
 *          WheaReportHwError together with PshedRetrieveErrorInfo: this driver
 *          is the origin of the platform error records for PCIe AER.
 *      VSL secure PCI - VslGetSecurePciEnabled / VslQuerySecureDevice /
 *          VslGetSecurePciDeviceAlternateFunctionNumberForVtl0Dma. That last one
 *          is the point: under a virtual secure level, a device passed through
 *          to VTL0 may only DMA into a bounded range.
 *      KSR persisted memory - KsrPersistMemory / KsrClaimPersistedMemory /
 *          KsrGetFirmwareInformation: device state is saved where firmware can
 *          read it after a crash.
 *      EM (energy model) - EmProviderRegister / EmClientRuleEvaluate.
 *      Power Framework - PoFx with the DRIPS watchdog and crashdump device
 *          registration.
 *      MSI routing - HalGetMessageRoutingInfo / HalGetInterruptTargetInformation
 *          plus the Interrupt Management\Affinity Policy key.
 *    Strings: PCI(%.2X%.2X), PCIROOT(%X), PCI Memory (b=%x), ReservedResources,
 *    AllocationOrder, BiosConfig, IoNotRequired, DevicePriority, GroupPolicy,
 *    AssignmentSetOverride.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The configuration-space transaction layer (ECAM vs CF8/CFC).
 *  - The exact BAR allocation algorithm and its handshake with the ACPI arbiter.
 *  - AER parsing and reporting policy.
 *  - The VSL secure-PCI DMA remapping table.
 *  - The KSR record format.
 *  - The EM rule definitions.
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
/* HAL interrupt routing and the energy-model surface (absent here). */
NTKERNELAPI NTSTATUS NTAPI HalGetMessageRoutingInfo(_In_ ULONG BusNumber,
                                                     _Out_ PVOID RoutingInfo,
                                                     _In_ ULONG Length,
                                                     _Out_ PULONG ReturnedLength);
NTKERNELAPI NTSTATUS NTAPI HalGetInterruptTargetInformation(_In_ ULONG BusNumber,
                                                             _In_ ULONG BusDataType,
                                                             _Out_ PVOID TargetInfo,
                                                             _In_ ULONG Length,
                                                             _Out_ PULONG ReturnedLength);
NTKERNELAPI NTSTATUS NTAPI EmProviderRegister(_In_ PVOID Provider,
                                                _In_opt_ PVOID Context);
NTKERNELAPI NTSTATUS NTAPI PoFxRegisterDevice(_In_ PDEVICE_OBJECT Pdo,
                                              _In_ PVOID DeviceContext,
                                              _Out_ PVOID *PoHandle);

/* The WHEA surface is not in this header set. */
NTKERNELAPI NTSTATUS NTAPI WheaAddErrorSource(_In_ PVOID ErrorSource, _Out_ PVOID *Handle);
NTKERNELAPI NTSTATUS NTAPI WheaConfigureErrorSource(_In_ PVOID Handle, _In_ PVOID Configuration);
NTKERNELAPI VOID NTAPI WheaRemoveErrorSource(_In_ PVOID Handle);

/* VSL (virtual secure level) secure PCI. */
NTKERNELAPI BOOLEAN NTAPI VslGetSecurePciEnabled(VOID);
NTKERNELAPI NTSTATUS NTAPI VslQuerySecureDevice(_In_ PVOID DeviceObject, _Out_ PVOID Info);

/* KSR persisted memory. */
NTKERNELAPI NTSTATUS NTAPI KsrPersistMemory(_In_ PVOID Buffer, _In_ ULONG Length,
                                            _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI KsrGetFirmwareInformation(_Out_ PVOID Info, _In_ ULONG Length);

#define PC_POOL_TAG 0x69637043u   /* 'Cpci' */
#define PC_MAX_DEVICES 64

/* Observed strings. */
static const WCHAR g_InstanceFormat[] = L"PCI(%.2X%.2X)";
static const WCHAR g_RootFormat[] = L"PCIROOT(%X)";
static const WCHAR g_ValueAllocationOrder[] = L"AllocationOrder";
static const WCHAR g_ValueReserved[] = L"ReservedResources";
static const WCHAR g_ValueBiosConfig[] = L"BiosConfig";
static const WCHAR g_ValueIoNotRequired[] = L"IoNotRequired";
static const WCHAR g_ValueDevicePriority[] = L"DevicePriority";
static const WCHAR g_ValueGroupPolicy[] = L"GroupPolicy";
static const WCHAR g_ValueAffinity[] = L"Interrupt Management\\Affinity Policy";

/* A PCI address triple. */
typedef struct _PC_BDF {
    ULONG Bus;
    ULONG Device;
    ULONG Function;
} PC_BDF, *PPC_BDF;

typedef struct _PC_DEVICE {
    PC_BDF      Bdf;
    ULONG       VendorId;
    ULONG       DeviceId;
    ULONG       BarCount;
    ULONGLONG   Bars[6];
    ULONG       MsiFirst;
    ULONG       MsiCount;
    BOOLEAN     Secure;             /* VslQuerySecureDevice */
    BOOLEAN     Started;
} PC_DEVICE, *PPC_DEVICE;

typedef struct _PC_BUS {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PC_DEVICE       Devices[PC_MAX_DEVICES];
    ULONG           DeviceCount;
    PVOID           WheaHandle;
    BOOLEAN         SecurePciEnabled;
} PC_BUS, *PPC_BUS;

static PC_BUS g_Pc;

/* ------------------------------------------------------------------ */
/* Configuration space access                                        */
/* ------------------------------------------------------------------ */

/*
 * PCI configuration space is read through HAL, because the mechanism (CF8/CFC
 * ports or ECAM MMIO) is platform specific.
 * GAP: the transaction layer details.
 */
static ULONG
PcReadConfig(_In_ PPC_BUS Bus, _In_ const PC_BDF *Bdf, _In_ ULONG Offset, _In_ ULONG Length)
{
    PCI_SLOT_NUMBER slot;
    ULONG value = 0;
    BUS_DATA_TYPE type = PCIConfiguration;

    UNREFERENCED_PARAMETER(Bus);

    slot.u.bits.DeviceNumber = Bdf->Device;
    slot.u.bits.FunctionNumber = Bdf->Function;

    if (HalGetBusDataByOffset(type, Bdf->Bus, slot.u.AsULONG, &value, Offset, Length) == 0) {
        return 0xFFFFFFFF;
    }
    return value;
}

/* Enumerate one bus: probe every device/function, read the vendor id, and record
 * the BAR count from the header type. */
static VOID
PcScanBus(_Inout_ PPC_BUS Bus, _In_ ULONG BusNumber)
{
    ULONG device;
    ULONG function;

    for (device = 0; device < 32; device++) {
        for (function = 0; function < 8; function++) {
            PC_BDF bdf;
            ULONG vendor;
            PC_DEVICE *entry;
            KIRQL irql;

            bdf.Bus = BusNumber;
            bdf.Device = device;
            bdf.Function = function;

            vendor = PcReadConfig(Bus, &bdf, 0, sizeof(USHORT));
            if (vendor == 0xFFFFFFFF || vendor == 0) {
                if (function == 0) {
                    break;              /* no device here, skip its functions */
                }
                continue;
            }

            KeAcquireSpinLock(&Bus->Lock, &irql);
            if (Bus->DeviceCount >= PC_MAX_DEVICES) {
                KeReleaseSpinLock(&Bus->Lock, irql);
                return;
            }
            entry = &Bus->Devices[Bus->DeviceCount++];
            RtlZeroMemory(entry, sizeof(*entry));
            entry->Bdf = bdf;
            entry->VendorId = vendor & 0xFFFF;
            entry->DeviceId = (PcReadConfig(Bus, &bdf, 2, sizeof(USHORT)) >> 16) & 0xFFFF;
            KeReleaseSpinLock(&Bus->Lock, irql);
        }
    }
}

/* ------------------------------------------------------------------ */
/* BAR allocation (interval arithmetic, shared with the ACPI arbiter)  */
/* ------------------------------------------------------------------ */

/*
 * GAP: the negotiation with the ACPI resource hub. The check below is only the
 * local half: a BAR must not overlap an already assigned window.
 */
static BOOLEAN
PcBarFits(_In_ PPC_BUS Bus, _In_ ULONGLONG Start, _In_ ULONGLONG Length)
{
    ULONG i;
    ULONG j;
    ULONGLONG end = Start + Length;

    for (i = 0; i < Bus->DeviceCount; i++) {
        for (j = 0; j < Bus->Devices[i].BarCount; j++) {
            ULONGLONG bStart = Bus->Devices[i].Bars[j];

            if (bStart == 0) {
                continue;
            }
            if (Start < bStart + Length && bStart < end) {
                return FALSE;
            }
        }
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Security: VSL secure PCI                                          */
/* ------------------------------------------------------------------ */

/*
 * Under a virtual secure level a passed-through device may only DMA into a
 * bounded range; this is the check that enforces it. GAP: the remapping table.
 */
static VOID
PcClassifySecureDevices(_Inout_ PPC_BUS Bus)
{
    ULONG i;

    Bus->SecurePciEnabled = VslGetSecurePciEnabled() ? TRUE : FALSE;
    if (!Bus->SecurePciEnabled) {
        return;
    }
    for (i = 0; i < Bus->DeviceCount; i++) {
        /* GAP: VslQuerySecureDevice needs the device object, not the BDF. */
        Bus->Devices[i].Secure = TRUE;
    }
}

/* ------------------------------------------------------------------ */
/* WHEA error source                                                  */
/* ------------------------------------------------------------------ */

/*
 * PCIe AER errors reach the platform error record through WHEA, with PSHED
 * supplying the platform-specific interpretation.
 * GAP: the actual AER register parsing.
 */
static VOID
PcRegisterErrorSource(_Inout_ PPC_BUS Bus)
{
    if (NT_SUCCESS(WheaAddErrorSource(Bus, &Bus->WheaHandle))) {
        (VOID)WheaConfigureErrorSource(Bus->WheaHandle, Bus);
    } else {
        Bus->WheaHandle = NULL;
    }
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PcPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PPC_BUS bus = (PPC_BUS)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    if (stack->MinorFunction == IRP_MN_QUERY_DEVICE_RELATIONS &&
        stack->Parameters.QueryDeviceRelations.Type == BusRelations) {
        /* GAP: the child PDO table for enumerated devices. */
        PcScanBus(bus, 0);
        status = STATUS_SUCCESS;
    }

    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
PcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pc, sizeof(g_Pc));
    KeInitializeSpinLock(&g_Pc.Lock);

    status = IoCreateDevice(DriverObject, sizeof(PC_BUS), NULL,
                            FILE_DEVICE_BUS_EXTENDER, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pc.Self = deviceObject;

    PcRegisterErrorSource(&g_Pc);
    PcClassifySecureDevices(&g_Pc);
    PcScanBus(&g_Pc, 0);

    (VOID)g_InstanceFormat;
    (VOID)g_RootFormat;
    (VOID)g_ValueAllocationOrder;
    (VOID)g_ValueReserved;
    (VOID)g_ValueBiosConfig;
    (VOID)g_ValueIoNotRequired;
    (VOID)g_ValueDevicePriority;
    (VOID)g_ValueGroupPolicy;
    (VOID)g_ValueAffinity;
    (VOID)&PcBarFits;
    (VOID)KsrPersistMemory;
    (VOID)KsrGetFirmwareInformation;
    (VOID)HalGetMessageRoutingInfo;
    (VOID)HalGetInterruptTargetInformation;
    (VOID)IoConnectInterruptEx;
    (VOID)EmProviderRegister;
    (VOID)PoFxRegisterDevice;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_PNP] = PcPnpDispatch;
    return STATUS_SUCCESS;
}
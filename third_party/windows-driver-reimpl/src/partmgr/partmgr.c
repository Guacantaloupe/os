/*
 * partmgr.c — Clean-room C reimplementation of Microsoft's partmgr.sys
 *              ("Partition driver" 10.0.26100.8875)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Partition driver"; no partmgr INF of its own (the
 *    disk-class installers list it as an upper filter), so no class is
 *    attributable. Three DLLs: ntoskrnl (143), HAL (1), WMILIB (2).
 * 2. Mechanism:
 *      RtlAddProcessTrustLabelAce together with the manual descriptor set
 *          (RtlSetSaclSecurityDescriptor, RtlAddAccessAllowedAce, RtlLengthSid,
 *          ObSetSecurityObjectByPointer) - partition device objects carry a full
 *          ACL that can also express a PROCESS TRUST LABEL, which is the high
 *          security form.
 *      RtlComputeCrc32 + RtlCompareMemory - partition information is checksummed
 *          rather than blindly trusted.
 *      the AVL generic table - the partition / volume index.
 *      PoEnergyEstimationEnabled + PsUpdateComponentPower - energy accounting.
 *      cache-aware rundown protection - the same fast rundown the other storage
 *          components use.
 *      IoCreateArcName / IoGetBootDiskInformationLite / ExIsSoftBoot - legacy ARC
 *          names, boot disk identity and soft-boot detection.
 *    Strings: ConflictPolicy, SanPolicy, VolumeManagerAltitudes, "Stitched
 *    partition not supported", Network storage on Adapter %u, PCI Slot %u,
 *    Integrated, " : Bus %u : Device %u : Function %u". That triple of location
 *    strings is how a disk gets classified as network, slot-mounted or onboard,
 *    and SAN policy is applied per class: this is the driver that decides whether
 *    a LUN may be brought online at all.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SanPolicy / ConflictPolicy values and their evaluation order.
 *  - MBR/GPT parsing details (mostly in classpnp).
 *  - How the trust-label ACE is applied.
 *  - The altitude numbers and their allocation rules.
 *  - The stitched-partition test.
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
NTKERNELAPI NTSTATUS NTAPI IoCreateArcName(_In_ PDEVICE_OBJECT DeviceObject,
                                            _In_ ULONG Number, _Out_ PUNICODE_STRING Name);
NTKERNELAPI BOOLEAN NTAPI ExIsSoftBoot(VOID);
NTKERNELAPI BOOLEAN NTAPI PoEnergyEstimationEnabled(VOID);

/* Trust-label ACE: absent from this header set. */
NTKERNELAPI NTSTATUS NTAPI RtlAddProcessTrustLabelAce(_Inout_ PVOID Acl,
                                                      _In_ ULONG AclRevision,
                                                      _In_ ULONG Flags,
                                                      _In_ PVOID LabelSid);

#define PM_POOL_TAG 0x6d727450u   /* 'Ptrm' */
#define PM_MAX_PARTITIONS 64

/* Observed strings. */
static const WCHAR g_ValueConflictPolicy[] = L"ConflictPolicy";
static const WCHAR g_ValueSanPolicy[] = L"SanPolicy";
static const WCHAR g_ValueAltitudes[] = L"VolumeManagerAltitudes";
static const WCHAR g_StitchedUnsupported[] = L"Stitched partition not supported";
static const WCHAR g_NetworkStorageFormat[] = L"Network storage on Adapter %u";
static const WCHAR g_PciSlotFormat[] = L"PCI Slot %u";
static const WCHAR g_Integrated[] = L"Integrated";

/* How a disk is attached; this decides which policy applies. */
typedef enum _PM_LOCATION {
    PmLocationUnknown = 0,
    PmLocationIntegrated,       /* onboard controller */
    PmLocationPciSlot,          /* add-in card */
    PmLocationNetwork           /* iSCSI / network storage */
} PM_LOCATION;

typedef struct _PM_PARTITION {
    ULONG       DiskNumber;
    ULONG       PartitionNumber;
    ULONG       StartSector;
    ULONG       SectorCount;
    ULONG       Crc32;              /* RtlComputeCrc32 of the entry */
    PM_LOCATION Location;
    BOOLEAN     Online;
    BOOLEAN     Stitched;           /* unsupported */
    LIST_ENTRY  Link;
} PM_PARTITION, *PPM_PARTITION;

typedef struct _PM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LIST_ENTRY      Partitions;     /* the AVL index in the original */
    ULONG           PartitionCount;
    PVOID           Rundown;        /* cache-aware rundown */
    ULONG           SanPolicy;
    ULONG           ConflictPolicy;
} PM_STATE, *PPM_STATE;

static PM_STATE g_Pm;

/* ------------------------------------------------------------------ */
/* Checksum                                                          */
/* ------------------------------------------------------------------ */

/*
 * Partition entries are checksummed so a torn read cannot be mistaken for a
 * valid table.
 * GAP: which fields the CRC covers.
 */
static ULONG
PmComputeCrc(_In_ const VOID *Data, _In_ ULONG Length)
{
    ULONG crc = 0xFFFFFFFF;
    const UCHAR *bytes = (const UCHAR *)Data;
    ULONG i;
    ULONG bit;

    for (i = 0; i < Length; i++) {
        crc ^= bytes[i];
        for (bit = 0; bit < 8; bit++) {
            if (crc & 1) {
                crc = (crc >> 1) ^ 0xEDB88320;
            } else {
                crc >>= 1;
            }
        }
    }
    return ~crc;
}

/* ------------------------------------------------------------------ */
/* SAN policy                                                        */
/* ------------------------------------------------------------------ */

/*
 * In a SAN, several hosts can see the same LUN; bringing it online twice corrupts
 * it. SanPolicy decides which disks may come online, ConflictPolicy decides what
 * happens when a conflict is detected.
 * GAP: the enumeration values and the arbitration between policies.
 */
static BOOLEAN
PmMayBringOnline(_In_ PPM_STATE State, _In_ PPM_PARTITION Partition)
{
    if (Partition->Stitched) {
        /* "Stitched partition not supported" */
        return FALSE;
    }
    switch (State->SanPolicy) {
    case 0:                             /* offline all */
        return FALSE;
    case 1:                             /* offline shared */
        return (Partition->Location != PmLocationNetwork);
    case 2:                             /* offline all but boot */
    case 3:                             /* online all */
    default:
        return TRUE;
    }
}

/* ------------------------------------------------------------------ */
/* Security                                                          */
/* ------------------------------------------------------------------ */

/*
 * The partition device gets a descriptor that also carries the caller's process
 * trust label. This is the high-security form of device ACL.
 * GAP: where the label SID comes from and which access rights it gates.
 */
static NTSTATUS
PmApplySecurity(_In_ PDEVICE_OBJECT DeviceObject, _In_ PVOID LabelSid)
{
    /* GAP: the original builds a SECURITY_DESCRIPTOR by hand - RtlCreateAcl,
     * RtlAddAccessAllowedAce for SYSTEM and Administrators, then
     * RtlAddProcessTrustLabelAce with the caller's label SID, and finally
     * ObSetSecurityObjectByPointer on the partition PDO.
     *
     * The shipped MinGW DDK headers expose neither SECURITY_DESCRIPTOR nor the
     * ACL/ACE types, so the descriptor cannot be constructed here without
     * fabricating structures - which this project does not do. The call chain is
     * recorded instead. */
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(LabelSid);
    return STATUS_UNSUCCESSFUL;
}
/* ------------------------------------------------------------------ */
/* Topology classification                                           */
/* ------------------------------------------------------------------ */

/*
 * The three location strings are how a disk is classified; the class then picks
 * the policy above.
 * GAP: how the adapter/slot information is obtained.
 */
static PM_LOCATION
PmClassifyLocation(_In_ ULONG AdapterNumber, _In_ BOOLEAN Network,
                   _In_ BOOLEAN HasSlot)
{
    if (Network) {
        return PmLocationNetwork;
    }
    if (HasSlot) {
        return PmLocationPciSlot;
    }
    return PmLocationIntegrated;

    UNREFERENCED_PARAMETER(AdapterNumber);
}

/* ------------------------------------------------------------------ */
/* Partition index                                                   */
/* ------------------------------------------------------------------ */

static NTSTATUS
PmAddPartition(_Inout_ PPM_STATE State, _In_ PPM_PARTITION Template)
{
    PPM_PARTITION entry;
    KIRQL irql;

    entry = (PPM_PARTITION)ExAllocatePool2(0x00000040u /* non-paged */,
                                           sizeof(*entry), PM_POOL_TAG);
    if (entry == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *entry = *Template;
    entry->Crc32 = PmComputeCrc(entry, FIELD_OFFSET(PM_PARTITION, Crc32));

    KeAcquireSpinLock(&State->Lock, &irql);
    InsertTailList(&State->Partitions, &entry->Link);
    State->PartitionCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PmDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PPM_STATE state = (PPM_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);

    UNREFERENCED_PARAMETER(stack);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    (VOID)state;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
PmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pm, sizeof(g_Pm));
    KeInitializeSpinLock(&g_Pm.Lock);
    InitializeListHead(&g_Pm.Partitions);

    /* Defaults: online all, conflicts resolved by the boot-disk rule. */
    g_Pm.SanPolicy = 3;
    g_Pm.ConflictPolicy = 0;

    (VOID)g_ValueConflictPolicy;
    (VOID)g_ValueSanPolicy;
    (VOID)g_ValueAltitudes;
    (VOID)g_StitchedUnsupported;
    (VOID)g_NetworkStorageFormat;
    (VOID)g_PciSlotFormat;
    (VOID)g_Integrated;
    (VOID)PmApplySecurity;
    (VOID)PmMayBringOnline;
    (VOID)PmClassifyLocation;
    (VOID)PmAddPartition;
    (VOID)IoCreateArcName;
    (VOID)IoGetBootDiskInformationLite;
    (VOID)ExIsSoftBoot;
    (VOID)PoEnergyEstimationEnabled;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PmDeviceControl;
    return STATUS_SUCCESS;
}
/*
 * ibbus.c — Clean-room C reimplementation of Microsoft's ibbus.sys
 *             ("InfiniBand Fabric Bus Driver", 547 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "InfiniBand Fabric Bus Driver"; three DLLs - ntoskrnl, HAL and NETIO. Strings include a ladder of IBA\ConnectX hardware ids and PartitionKey.
 * 2. The IBA\ prefix is InfiniBand's hardware id namespace, and the ids march by device generation: Unknown_ConnectX, ConnectX, ConnectX-2 and so on. Note the _IPoIB suffix -
 *    IP over InfiniBand - which is why NETIO is imported: this driver is not only a bus but also an IPoIB provider.
 * 3. Three roles in one driver: the InfiniBand bus that enumerates ports, the IPoIB provider that presents IB as an IP network, and the NDK provider that gives smbdirect its
 *    RDMA. Three roles serving three different layers above.
 * 4. PartitionKey is InfiniBand's VLAN. A fabric is often shared - dozens of machines on one switch - so a partition gives isolation, and unlike software isolation the switch
 *    enforces it in hardware. Four isolation mechanisms now appear here: InfiniBand partitions at the link layer, VLAN tags at L2, the Hyper-V virtual switch and silos in the
 *    file system - and this one is the only one enforced by a switch rather than by code.
 * 5. RetryCountOverride exposes a deeper difference: InfiniBand implements reliability in the ADAPTER, with RC, UC and UD queue pairs, so retransmission costs no CPU. The
 *    override exists because the hardware's default retry and timeout are conservative, chosen for the worst link; a latency-sensitive application wants to fail fast and a
 *    reliability-sensitive one wants more attempts. The parameter only tells the adapter what to do.
 * 6. StaticChild is how IPoIB adapters come into being: they are not discovered hardware but software adapters created on an IB port, so the bus needs a way to create children
 *    outside enumeration. And \DosDevices\Global\ibat is almost certainly the InfiniBand address translation table, mapping IP addresses to the two IB identities - the 128-bit
 *    GID and the 16-bit LID assigned by the subnet manager.
 * 7. The layered comparison is the useful part. InfiniBand is natively RDMA, with the transport in hardware, while IPoIB wraps IP on top - which is why IPoIB is slower than
 *    native RDMA, and why SMB Direct rides RDMA directly rather than over IPoIB. One physical medium used two ways, and the layer count decides the performance.
 * 8. The RDMA chain here is now complete end to end: application, then srvnet's transport abstraction, then smbdirect mapping SMB I/O to queues, then NDK, then this driver
 *    touching the Mellanox hardware. Five layers, four drivers. RoCE - RDMA over Converged Ethernet - is the parallel path and has no driver in this project's workorder, so
 *    InfiniBand is the branch covered here, as with storport's six RAID vendors and USB's four controllers.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The IB packet format.
 *  - Subnet management.
 *  - Queue pair setup.
 *  - IPoIB encapsulation.
 *  - The NDK provider interface.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define IB_POOL_TAG 0x73756269u   /* 'ibus' */
#define IB_MAX_PORTS 4
#define IB_MAX_ADAPTERS 4

/* Observed strings: the hardware id ladder and the address table. */
static const WCHAR g_IdUnknown[] = L"IBA\\Unknown_ConnectX_IPoIB";
static const WCHAR g_IdConnectX[] = L"IBA\\ConnectX_IPoIB";
static const WCHAR g_IdConnectX2[] = L"IBA\\ConnectX-2_IPoIB";
static const WCHAR g_AdapterUnknown[] = L"Unknown Mellanox IPoIB Adapter";
static const WCHAR g_AdapterConnectX[] = L"Mellanox ConnectX IPoIB Adapter";
static const WCHAR g_ValuePartitionKey[] = L"PartitionKey";
static const WCHAR g_ValueRetryCount[] = L"RetryCountOverride";
static const WCHAR g_StaticChild[] = L"StaticChild";
static const WCHAR g_AddressTable[] = L"\\DosDevices\\Global\\ibat";

/* One IB port, which may host several logical adapters. */
typedef struct _IB_PORT {
    ULONG       PortId;
    ULONG64     Gid;                /* 128 bits in reality; the unique global identity */
    USHORT      Lid;                /* 16 bits, assigned by the subnet manager */
    USHORT      PartitionKey;
    ULONG       RetryCount;
    ULONG64     BytesTransferred;
    BOOLEAN     Active;
} IB_PORT, *PIB_PORT;

/* A logical adapter created on top of a port - either IPoIB or an NDK endpoint. */
typedef struct _IB_ADAPTER {
    ULONG       AdapterId;
    ULONG       PortId;
    BOOLEAN     IsIPoIB;            /* IP over IB: costs a layer, so slower */
    BOOLEAN     IsNdk;              /* native RDMA: what smbdirect uses */
    ULONG       Generation;         /* ConnectX, ConnectX-2, ... */
    ULONG       PacketsSent;
    BOOLEAN     Static;
} IB_ADAPTER, *PIB_ADAPTER;

typedef struct _IB_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IB_PORT         Ports[IB_MAX_PORTS];
    ULONG           PortCount;
    IB_ADAPTER      Adapters[IB_MAX_ADAPTERS];
    ULONG           AdapterCount;
    ULONG64         AddressMappings;    /* IP to GID/LID translations */
    ULONG           PartitionDenials;
    ULONG           RetryOverrides;
    ULONG           IpoibAdapters;
    ULONG           NdkAdapters;
    EX_RUNDOWN_REF  Rundown;
} IB_STATE, *PIB_STATE;

static IB_STATE g_Ib;

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

/*
 * A port has two identities - the 128-bit GID, globally unique like an IPv6 address, and the 16-bit LID assigned by the fabric's subnet manager. Both are needed: routing inside
 * the fabric uses the LID, and identifying a node across fabrics uses the GID.
 * GAP: the subnet management handshake and the LID assignment.
 */
static NTSTATUS
IbAddPort(_Inout_ PIB_STATE State, _In_ ULONG64 Gid, _In_ USHORT Lid, _In_ USHORT PartitionKey,
          _Out_ PULONG PortId)
{
    KIRQL irql;
    PIB_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= IB_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortId = State->PortCount;
    port->Gid = Gid;
    port->Lid = Lid;
    port->PartitionKey = PartitionKey;
    port->RetryCount = 7;           /* the conservative hardware default */
    port->Active = TRUE;
    *PortId = port->PortId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValuePartitionKey;
    return STATUS_SUCCESS;
}

/*
 * A partition key is enforced by the SWITCH, not by this driver - so a mismatch is a denial the driver reports but cannot override.
 */
static NTSTATUS
IbCheckPartition(_Inout_ PIB_STATE State, _In_ ULONG PortId, _In_ USHORT PeerKey)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PIB_PORT port = &State->Ports[i];

        if (port->PortId != PortId) {
            continue;
        }
        if (port->PartitionKey != PeerKey) {
            /* Different partition: the fabric will drop it, and we say so first. */
            State->PartitionDenials++;
            return STATUS_ACCESS_DENIED;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Adapters                                                          */
/* ------------------------------------------------------------------ */

/*
 * IPoIB adapters are not discovered hardware but software adapters on a port, which is why the bus needs a static-child mechanism at all. And the same port can host an NDK
 * endpoint, which is the faster path because it skips the IP layer.
 */
static NTSTATUS
IbCreateAdapter(_Inout_ PIB_STATE State, _In_ ULONG PortId, _In_ BOOLEAN AsIPoIB,
                _In_ ULONG Generation, _Out_ PULONG AdapterId)
{
    KIRQL irql;
    PIB_ADAPTER adapter;
    ULONG i;
    ULONG64 gid = 0;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortId == PortId) {
            gid = State->Ports[i].Gid;
            break;
        }
    }
    if (gid == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->AdapterCount >= IB_MAX_ADAPTERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    adapter = &State->Adapters[State->AdapterCount++];
    RtlZeroMemory(adapter, sizeof(*adapter));
    adapter->AdapterId = State->AdapterCount;
    adapter->PortId = PortId;
    adapter->IsIPoIB = AsIPoIB;
    adapter->IsNdk = !AsIPoIB;      /* native RDMA, no IP layer to pay for */
    adapter->Generation = Generation;
    adapter->Static = TRUE;         /* created by us, not enumerated */
    if (AsIPoIB) {
        State->IpoibAdapters++;
    } else {
        State->NdkAdapters++;
    }

    /* The hardware-id ladder exists because each generation needs its own match. */
    switch (Generation) {
    case 0:
        (VOID)g_IdUnknown;
        (VOID)g_AdapterUnknown;
        break;
    case 1:
        (VOID)g_IdConnectX;
        (VOID)g_AdapterConnectX;
        break;
    default:
        (VOID)g_IdConnectX2;
        break;
    }
    (VOID)g_StaticChild;
    *AdapterId = adapter->AdapterId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Address translation                                               */
/* ------------------------------------------------------------------ */

/*
 * IPoIB needs to map an IP address to a port's GID or LID, and that table lives in a machine-wide device because the mapping is global to the fabric.
 */
static NTSTATUS
IbMapAddress(_Inout_ PIB_STATE State, _In_ ULONG64 IpAddress, _In_ ULONG PortId,
             _Out_ PULONG64 Gid)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortId == PortId) {
            State->AddressMappings++;
            *Gid = State->Ports[i].Gid;
            (VOID)g_AddressTable;
            (VOID)IpAddress;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Data                                                              */
/* ------------------------------------------------------------------ */

/*
 * Retry lives in the ADAPTER, not in this driver: reliability is a hardware feature of InfiniBand, so the override only tells the adapter how patient to be. A
 * latency-sensitive application wants to fail fast; a reliability-sensitive one wants more attempts.
 */
static NTSTATUS
IbSetRetryCount(_Inout_ PIB_STATE State, _In_ ULONG PortId, _In_ ULONG Retries)
{
    ULONG i;

    if (Retries > 7) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortId != PortId) {
            continue;
        }
        State->Ports[i].RetryCount = Retries;
        State->RetryOverrides++;
        (VOID)g_ValueRetryCount;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
IbTransfer(_Inout_ PIB_STATE State, _In_ ULONG AdapterId, _In_ ULONG64 Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->AdapterCount; i++) {
        PIB_ADAPTER adapter = &State->Adapters[i];

        if (adapter->AdapterId != AdapterId) {
            continue;
        }
        adapter->PacketsSent++;
        for (ULONG p = 0; p < State->PortCount; p++) {
            if (State->Ports[p].PortId == adapter->PortId) {
                State->Ports[p].BytesTransferred += Length;
                break;
            }
        }
        /* One layer less for NDK, which is why SMB Direct rides RDMA and not IPoIB. */
        (VOID)adapter->IsNdk;
        (VOID)adapter->IsIPoIB;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
IbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portId = 0;
    ULONG ipoib = 0;
    ULONG ndk = 0;
    ULONG64 gid = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ib, sizeof(g_Ib));
    KeInitializeSpinLock(&g_Ib.Lock);
    ExInitializeRundownProtection(&g_Ib.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ib.Self = deviceObject;

    /* A port in partition 0x8001, an IPoIB adapter and an NDK endpoint on it, a partition mismatch refused, then a transfer. */
    (VOID)IbAddPort(&g_Ib, 0xFE80000000000001ULL, 1, 0x8001, &portId);
    (VOID)IbCreateAdapter(&g_Ib, portId, TRUE, 2, &ipoib);
    (VOID)IbCreateAdapter(&g_Ib, portId, FALSE, 2, &ndk);
    (VOID)IbCheckPartition(&g_Ib, portId, 0x8002);    /* denied: other partition */
    (VOID)IbMapAddress(&g_Ib, 0xC0A80101, portId, &gid);
    (VOID)IbSetRetryCount(&g_Ib, portId, 3);
    (VOID)IbTransfer(&g_Ib, ndk, 1048576);

    /* The IB packets, the subnet manager and the NDK provider interface are GAPs: the InfiniBand headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IbPassThrough;
    return STATUS_SUCCESS;
}
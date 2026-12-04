/*
 * netadaptercx.c — Clean-room C reimplementation of Microsoft's NetAdapterCx.sys
 *                   ("Network Adapter Class Extension for WDF", 391 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Network Adapter Class Extension for WDF"; five DLLs - ntoskrnl, WDFLDR, NDIS, WppRecorder and NETIO. Strings include a family of ms_fragment_*
 *    and ms_packet_* metadata keys and a C++-style NxAdapter::InitializePowerManagement.
 * 2. This is a KMDF class extension for network adapters, and its purpose is to replace writing a raw NDIS miniport. A traditional miniport registers itself, dispatches
 *    OIDs, manages queues, power and statistics - hundreds of lines of boilerplate; a NetAdapterCx client writes the receive and transmit paths and the hardware access.
 *    Internally it IS NDIS, so the arrangement is a framework wrapping a framework.
 * 3. The ms_fragment_* and ms_packet_* keys are the metadata model, and it is the real innovation: NET_PACKET for a packet, NET_FRAGMENT for a buffer, NET_RING for a circular
 *    container, plus named metadata fields for virtual and logical addresses, MDLs, NetMemory, RSS hashes, VLAN tags and Wi-Fi exemption actions. Traditional NDIS has a
 *    fixed NET_BUFFER_LIST control block, so adding a field changes the ABI; here a driver registers the fields it needs and the framework allocates offsets by NAME. The
 *    most modern answer to structure evolution in this project, and it solves NDIS's long-standing ABI rigidity.
 * 4. *NumRssQueues shows the framework owning RSS: the driver declares a queue count and the ring model makes per-CPU lock-free receive natural. Parallelism by queue, as
 *    stornvme does for storage.
 * 5. The double colon in NxAdapter::InitializePowerManagement is the first proof in this project that a driver is written in C++ - and it fits, because KMDF's object model
 *    with inherited types and reference counting suits classes and RAII. WUDFRd's source path contained object.hpp, pointing the same way for the WDF family.
 * 6. The generational ladder for network drivers is now visible: raw NDIS miniports such as netvsc and bthpan, then intermediate and filter drivers such as NdisImPlatform
 *    and l2bridge, and now a class-extension client where the boilerplate is gone. Exactly parallel to SerCx 1.0 handing over the framework and SerCx2 handing over the
 *    logic, so Windows' class-extension strategy is consistent: move boilerplate from driver to framework, generation by generation. Progressive abstraction rather than
 *    revolution - and three domains now show three generations each: network, serial and storage.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The NET_RING implementation.
 *  - Metadata table allocation.
 *  - RSS queue management.
 *  - The NDIS interface.
 *  - The power state machine.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define NA_POOL_TAG 0x6361646eu   /* 'ndac' */
#define NA_MAX_RINGS 4
#define NA_MAX_METADATA 8

/* Observed strings: the named metadata fields are the innovation. */
static const WCHAR g_FragVirtual[] = L"ms_fragment_virtualaddress";
static const WCHAR g_FragLogical[] = L"ms_fragment_logicaladdress";
static const WCHAR g_FragMdl[] = L"ms_fragment_mdl";
static const WCHAR g_FragNetMemory[] = L"ms_fragment_netmemory";
static const WCHAR g_FragReturnContext[] = L"ms_fragment_returncontext";
static const WCHAR g_PacketHash[] = L"ms_packet_hash";
static const WCHAR g_PacketVlan[] = L"ms_packet_ieee8021q";
static const WCHAR g_PacketWifiExempt[] = L"ms_packet_wifiexemptionaction";
static const WCHAR g_ValueNumRssQueues[] = L"*NumRssQueues";
static const WCHAR g_PowerInit[] = L"NxAdapter::InitializePowerManagement";
static const WCHAR g_InitAllocate[] = L"NetAdapterInitAllocateCommon";
static const WCHAR g_LightweightInit[] = L"imp_NetAdapterLightweightInitAllocate";

/* The framework's three object kinds, replacing NET_BUFFER_LIST. */
typedef enum _NA_KIND {
    NaKindPacket = 0,               /* NET_PACKET */
    NaKindFragment,                 /* NET_FRAGMENT */
    NaKindRing                      /* NET_RING */
} NA_KIND;

/* A named metadata field: registered by name so no ABI changes. */
typedef struct _NA_METADATA {
    PCWSTR      Name;
    ULONG       Offset;             /* assigned by the framework */
    ULONG       Size;
    BOOLEAN     Registered;
} NA_METADATA, *PNA_METADATA;

typedef struct _NA_RING {
    ULONG       RingId;
    NA_KIND     Kind;
    ULONG       Capacity;
    ULONG       Head;
    ULONG       Tail;
    ULONG       CpuIndex;           /* per-CPU rings make receive lock-free */
    ULONG       PacketsProcessed;
    BOOLEAN     Active;
} NA_RING, *PNA_RING;

typedef struct _NA_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NA_RING         Rings[NA_MAX_RINGS];
    ULONG           RingCount;
    NA_METADATA     Metadata[NA_MAX_METADATA];
    ULONG           MetadataCount;
    ULONG           RssQueues;
    ULONG           PacketsIn;
    ULONG           PacketsOut;
    ULONG           RingFullEvents;
    ULONG           ABICompatibleAdditions;   /* fields added with no ABI change */
    BOOLEAN         PowerManaged;
    EX_RUNDOWN_REF  Rundown;
} NA_STATE, *PNA_STATE;

static NA_STATE g_Na;

/* ------------------------------------------------------------------ */
/* Metadata                                                          */
/* ------------------------------------------------------------------ */

/*
 * The point of named metadata: a driver asks for the fields it needs and the framework assigns offsets, so a new field costs no ABI change. Traditional NDIS's fixed control
 * block means every addition is a breaking change, which is why this is the framework's real advance.
 * GAP: the metadata descriptor allocation and the packet layout construction.
 */
static NTSTATUS
NaRegisterMetadata(_Inout_ PNA_STATE State, _In_ PCWSTR Name, _In_ ULONG Size,
                   _In_ BOOLEAN IsNewField, _Out_ PULONG Offset)
{
    KIRQL irql;
    PNA_METADATA entry;
    ULONG running = 0;
    ULONG i;

    if (Name == NULL || Size == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->MetadataCount >= NA_MAX_METADATA) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    /* Offsets are appended in registration order, which is what makes it extensible. */
    for (i = 0; i < State->MetadataCount; i++) {
        running += State->Metadata[i].Size;
    }
    entry = &State->Metadata[State->MetadataCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->Name = Name;
    entry->Offset = running;
    entry->Size = Size;
    entry->Registered = TRUE;
    if (IsNewField) {
        /* A new field with no ABI consequence: the whole reason for this design. */
        State->ABICompatibleAdditions++;
    }
    *Offset = entry->Offset;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_FragVirtual;
    (VOID)g_FragLogical;
    (VOID)g_FragMdl;
    (VOID)g_FragNetMemory;
    (VOID)g_FragReturnContext;
    (VOID)g_PacketHash;
    (VOID)g_PacketVlan;
    (VOID)g_PacketWifiExempt;
    (VOID)g_InitAllocate;
    (VOID)g_LightweightInit;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Rings                                                             */
/* ------------------------------------------------------------------ */

/*
 * A ring per kind, and in practice a ring per CPU: with each processor owning its own ring there is no lock on the receive path at all, which is what the model was designed
 * for and what RSS needs.
 */
static NTSTATUS
NaCreateRing(_Inout_ PNA_STATE State, _In_ NA_KIND Kind, _In_ ULONG Capacity,
             _In_ ULONG CpuIndex, _Out_ PULONG RingId)
{
    KIRQL irql;
    PNA_RING ring;

    if (Capacity == 0 || Kind > NaKindRing) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RingCount >= NA_MAX_RINGS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ring = &State->Rings[State->RingCount++];
    RtlZeroMemory(ring, sizeof(*ring));
    ring->RingId = State->RingCount;
    ring->Kind = Kind;
    ring->Capacity = Capacity;
    ring->CpuIndex = CpuIndex;
    ring->Active = TRUE;
    *RingId = ring->RingId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueNumRssQueues;
    (VOID)g_PowerInit;
    return STATUS_SUCCESS;
}

/*
 * The framework-visible head and tail: a full ring means the driver must post what it has before taking more, and the count makes that visible rather than silent.
 */
static NTSTATUS
NaIndicatePacket(_Inout_ PNA_STATE State, _In_ ULONG RingId, _In_ BOOLEAN Receive)
{
    ULONG i;

    for (i = 0; i < State->RingCount; i++) {
        PNA_RING ring = &State->Rings[i];

        if (ring->RingId != RingId || !ring->Active) {
            continue;
        }
        if (ring->Head - ring->Tail >= ring->Capacity) {
            State->RingFullEvents++;
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        ring->Head++;
        ring->PacketsProcessed++;
        if (Receive) {
            State->PacketsIn++;
        } else {
            State->PacketsOut++;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
NaSetRssQueues(_Inout_ PNA_STATE State, _In_ ULONG Queues)
{
    /* One ring per queue is the normal mapping. */
    State->RssQueues = Queues;
}

/* ------------------------------------------------------------------ */
/* Power                                                             */
/* ------------------------------------------------------------------ */

/*
 * A class extension's job is to own the boilerplate - power, OID dispatch, statistics - so the client driver writes only its hardware. This is the power half.
 */
static NTSTATUS
NaInitializePowerManagement(_Inout_ PNA_STATE State, _In_ BOOLEAN Supported)
{
    if (!Supported) {
        return STATUS_NOT_SUPPORTED;
    }
    State->PowerManaged = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
NaPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG offset = 0;
    ULONG ringA = 0;
    ULONG ringB = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Na, sizeof(g_Na));
    KeInitializeSpinLock(&g_Na.Lock);
    ExInitializeRundownProtection(&g_Na.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Na.Self = deviceObject;

    /* Two metadata fields registered (a new one costs no ABI change), a packet ring and a fragment ring, then packets indicated. */
    (VOID)NaRegisterMetadata(&g_Na, g_FragVirtual, 8, FALSE, &offset);
    (VOID)NaRegisterMetadata(&g_Na, g_PacketHash, 4, TRUE, &offset);
    (VOID)NaCreateRing(&g_Na, NaKindPacket, 64, 0, &ringA);
    (VOID)NaCreateRing(&g_Na, NaKindFragment, 128, 1, &ringB);
    (VOID)NaIndicatePacket(&g_Na, ringA, TRUE);
    (VOID)NaIndicatePacket(&g_Na, ringA, FALSE);
    NaSetRssQueues(&g_Na, 2);
    (VOID)NaInitializePowerManagement(&g_Na, TRUE);

    /* The ring implementation, the metadata layout and the NDIS bridge are GAPs: the NetAdapterCx headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NaPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NaPassThrough;
    return STATUS_SUCCESS;
}
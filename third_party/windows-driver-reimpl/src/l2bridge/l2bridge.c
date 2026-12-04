/*
 * l2bridge.c — Clean-room C reimplementation of Microsoft's l2bridge.sys
 *               ("Network driver for bridging packets between mbb, wifi, and ethernet networks", 111 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription names the three media it bridges - mbb (mobile broadband), wifi and ethernet;
 *    three DLLs - ntoskrnl, NDIS and NETIO - and the string "L2Bridge NDIS LWF" settle its type.
 * 2. Its uses are mobile hotspot (cellular shared over Wi-Fi), part of Switch Embedded Teaming, and bridging
 *    Wi-Fi to ethernet for Hyper-V's virtual switch.
 * 3. Layer-2 bridging looks simple and is not, for three reasons. The media differ: ethernet has a fixed frame
 *    and a 1500 byte MTU, 802.11 has a 24+ byte header with three or four address fields, and cellular is
 *    usually point to point with no real ethernet segment at all. Wireless is not a broadcast domain, since
 *    clients cannot talk to each other directly and a bridge must relay for them. And the MTUs differ, so
 *    oversized frames must be dropped and reported, because layer 2 has no fragmentation.
 *    This is a harder version of the media-conversion problem mausbip had: that one reconstructed a TIME axis,
 *    this one has to reconstruct the semantics of an entire link layer.
 * 4. MmGetSystemRoutineAddressEx is a run-time symbol lookup with the module name supplied. A bridge may have
 *    to load on older kernels without importing newer symbols, so it resolves them dynamically and degrades
 *    gracefully instead of failing to load.
 * 5. The classic trap of any layer-2 bridge is the loop: two ports wired into a cycle turn one broadcast frame
 *    into a storm that saturates the network in seconds. Ethernet solves it with spanning tree, which needs 30
 *    seconds to converge, while a Windows bridge has to work immediately - so the rule implemented here is the
 *    cheap one that catches the common case: never send a frame back out of the port it arrived on.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The bridge table structure and ageing.
 *  - Three and four address 802.11 frame conversion.
 *  - The MTU policy.
 *  - How loops are actually prevented.
 *  - The interface to Switch Embedded Teaming.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define LB_POOL_TAG 0x62726c6cu   /* 'llrb' */
#define LB_MAX_PORTS 4
#define LB_MAX_ENTRIES 16
#define LB_MIN_MTU 576
#define LB_MAX_MTU 1500
#define LB_WIFI_MTU 2304            /* 802.11 allows more than ethernet */

/* Observed strings. */
static const WCHAR g_FilterType[] = L"L2Bridge NDIS LWF";
static const WCHAR g_DeviceName[] = L"\\device\\l2bridge";
static const WCHAR g_InterfaceGuid[] = L"{F15DC512-1E94-4CDB-9B42-27A953C64E67}";

/* The three media. Their frame formats are not interchangeable, which is the whole problem. */
typedef enum _LB_MEDIA {
    LbMediaEthernet = 0,
    LbMediaWifi,
    LbMediaMbb                     /* cellular: often point-to-point, no ethernet segment */
} LB_MEDIA;

typedef struct _LB_PORT {
    ULONG       PortIndex;
    LB_MEDIA    Media;
    ULONG       Mtu;
    ULONG64     FramesIn;
    ULONG64     FramesOut;
    ULONG       TooBigDropped;
    BOOLEAN     Up;
} LB_PORT, *PLB_PORT;

/* A learned address: which port a MAC lives on. */
typedef struct _LB_ENTRY {
    UCHAR       Mac[6];
    ULONG       PortIndex;
    ULONG64     LastSeenTick;
    BOOLEAN     Valid;
} LB_ENTRY, *PLB_ENTRY;

typedef struct _LB_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LB_PORT         Ports[LB_MAX_PORTS];
    ULONG           PortCount;
    LB_ENTRY        Table[LB_MAX_ENTRIES];
    ULONG           EntriesLearned;
    ULONG           Floods;         /* unknown destination: sent everywhere except the source */
    ULONG           LoopsPrevented; /* would have gone back out of the arriving port */
    ULONG64         CurrentTick;
    ULONG           AgeLimitTicks;
    EX_RUNDOWN_REF  Rundown;
} LB_STATE, *PLB_STATE;

static LB_STATE g_Lb;

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
LbAddPort(_Inout_ PLB_STATE State, _In_ ULONG PortIndex, _In_ LB_MEDIA Media, _In_ ULONG Mtu)
{
    KIRQL irql;
    PLB_PORT port;

    if (Mtu < LB_MIN_MTU || Mtu > LB_WIFI_MTU) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= LB_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = PortIndex;
    port->Media = Media;
    port->Mtu = Mtu;
    port->Up = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_FilterType;
    (VOID)g_DeviceName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Learning                                                          */
/* ------------------------------------------------------------------ */

/*
 * A bridge learns which port each source MAC arrives on, so later frames to that MAC can be sent out one port
 * instead of flooded. The entries age: a laptop that moves from Wi-Fi to ethernet must migrate, and a stale
 * entry would keep sending its frames to the wrong medium.
 */
static VOID
LbLearn(_Inout_ PLB_STATE State, _In_reads_(6) const UCHAR *Mac, _In_ ULONG PortIndex)
{
    ULONG i;
    ULONG freeSlot = LB_MAX_ENTRIES;
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < LB_MAX_ENTRIES; i++) {
        PLB_ENTRY entry = &State->Table[i];

        if (!entry->Valid) {
            if (freeSlot == LB_MAX_ENTRIES) {
                freeSlot = i;
            }
            continue;
        }
        if (RtlEqualMemory(entry->Mac, Mac, 6)) {
            entry->PortIndex = PortIndex;
            entry->LastSeenTick = State->CurrentTick;
            KeReleaseSpinLock(&State->Lock, irql);
            return;
        }
        if (State->CurrentTick - entry->LastSeenTick > State->AgeLimitTicks) {
            entry->Valid = FALSE;       /* aged out */
            if (freeSlot == LB_MAX_ENTRIES) {
                freeSlot = i;
            }
        }
    }
    if (freeSlot < LB_MAX_ENTRIES) {
        RtlCopyMemory(State->Table[freeSlot].Mac, Mac, 6);
        State->Table[freeSlot].PortIndex = PortIndex;
        State->Table[freeSlot].LastSeenTick = State->CurrentTick;
        State->Table[freeSlot].Valid = TRUE;
        State->EntriesLearned++;
    }
    KeReleaseSpinLock(&State->Lock, irql);
}

/* ------------------------------------------------------------------ */
/* Forwarding                                                        */
/* ------------------------------------------------------------------ */

/*
 * The decision procedure, and the important clause is the last one: a frame must never go back out of the port
 * it arrived on. That single rule is what stops a two-port loop from becoming a broadcast storm, and it costs
 * nothing to enforce. It cannot catch every topology - a three-port cycle still loops - but it catches the one
 * that actually happens.
 * GAP: the actual NDIS send and the 802.11 address-field conversion.
 */
static NTSTATUS
LbForward(_Inout_ PLB_STATE State, _In_ ULONG ArrivalPort, _In_reads_(6) const UCHAR *Destination,
          _In_ ULONG FrameLength)
{
    PLB_PORT arrival;
    ULONG i;
    ULONG targetPort = LB_MAX_PORTS;

    if (ArrivalPort >= State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }
    arrival = &State->Ports[ArrivalPort];
    if (!arrival->Up) {
        return STATUS_UNSUCCESSFUL;
    }
    arrival->FramesIn++;

    /* A frame larger than the arrival medium's MTU should never have arrived. */
    if (FrameLength > arrival->Mtu) {
        arrival->TooBigDropped++;
        return STATUS_INVALID_PARAMETER;
    }

    /* Known destination: one port. Unknown: flood. */
    for (i = 0; i < LB_MAX_ENTRIES; i++) {
        if (State->Table[i].Valid && RtlEqualMemory(State->Table[i].Mac, Destination, 6)) {
            targetPort = State->Table[i].PortIndex;
            break;
        }
    }

    if (targetPort == LB_MAX_PORTS) {
        State->Floods++;
        for (i = 0; i < State->PortCount; i++) {
            if (i == ArrivalPort) {
                State->LoopsPrevented++;
                continue;               /* never back out of the arrival port */
            }
            if (State->Ports[i].Up && FrameLength <= State->Ports[i].Mtu) {
                State->Ports[i].FramesOut++;
            } else if (State->Ports[i].Up) {
                State->Ports[i].TooBigDropped++;    /* layer 2 cannot fragment */
            }
        }
        return STATUS_SUCCESS;
    }

    if (targetPort == ArrivalPort) {
        State->LoopsPrevented++;
        return STATUS_SUCCESS;          /* destination is on the arrival port: filter */
    }
    if (FrameLength > State->Ports[targetPort].Mtu) {
        State->Ports[targetPort].TooBigDropped++;
        return STATUS_INVALID_PARAMETER;
    }
    State->Ports[targetPort].FramesOut++;
    (VOID)g_InterfaceGuid;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
LbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING name;
    UCHAR mac[6];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Lb, sizeof(g_Lb));
    KeInitializeSpinLock(&g_Lb.Lock);
    ExInitializeRundownProtection(&g_Lb.Rundown);
    g_Lb.CurrentTick = 1000;
    g_Lb.AgeLimitTicks = 300;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Lb.Self = deviceObject;

    /* Wi-Fi (2304 MTU), ethernet (1500) and cellular (1400): a hotspot in the making. */
    (VOID)LbAddPort(&g_Lb, 0, LbMediaWifi, LB_WIFI_MTU);
    (VOID)LbAddPort(&g_Lb, 1, LbMediaEthernet, LB_MAX_MTU);
    (VOID)LbAddPort(&g_Lb, 2, LbMediaMbb, 1400);

    RtlZeroMemory(mac, sizeof(mac));
    mac[0] = 0x02;                      /* locally administered */
    mac[5] = 0x11;
    LbLearn(&g_Lb, mac, 1);
    (VOID)LbForward(&g_Lb, 0, mac, 1200);       /* known: out port 1 */

    mac[5] = 0x22;
    (VOID)LbForward(&g_Lb, 1, mac, 1200);       /* unknown: flood except port 1 */

    /* The NDIS LWF registration is a GAP: ndis.h is not in this header set, so it is recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = LbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LbPassThrough;
    return STATUS_SUCCESS;
}
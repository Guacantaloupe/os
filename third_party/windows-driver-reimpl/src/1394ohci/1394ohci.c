/*
 * 1394ohci.c — Clean-room C reimplementation of Microsoft's 1394ohci.sys
 *                ("1394 OpenHCI Driver", 288 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "1394 OpenHCI Driver"; four DLLs - ntoskrnl, HAL, WppRecorder and WDFLDR. Strings include "1394 Bus", the V1394\ id prefix and a family of
 *    compatibility switches.
 * 2. This fills the layer beneath sbp2port, analysed earlier: sbp2port carries SCSI over 1394, and this drives the OHCI controller underneath. Note that sbp2port is not
 *    imported here - the dependency runs the other way, sbp2port consumes the bus interface this provides.
 * 3. 1394 is the IEEE standard number, not a version or a speed, which makes this the only driver in the project named purely after a standard's number. And OHCI collides: USB's
 *    Open Host Controller Interface and 1394's are different standards sharing an acronym - the second such collision here, after KSR's two meanings in fvevol's world and
 *    volmgrx's registry key.
 * 4. The compatibility switches tell a story of wildly inconsistent silicon. UseQuadletReadsForEnumeration is the clearest: the specification permits block reads of a node's
 *    configuration ROM, but some chipsets get block reads wrong so only four-byte quadlet reads work, and the driver has to fall back. Generation count, gap count and persistent
 *    cycle starts all point the same way.
 * 5. EnabletLabelBitmap has a typo - Enablet for Enable - the fifth misspelling in this project and, like AppvVfs's "inforamtion", inside a registry VALUE NAME. That is worse than
 *    a diagnostic string, and worse still here than a normal API, because hardware vendors may hard-code these switch names: a compatibility switch's name has to be permanent,
 *    so the typo is too.
 * 6. The deeper reason for all that tolerance is that 1394 is a PEER-TO-PEER bus. USB has a host that polls, so the controller only deals with what it initiates; 1394 has no
 *    such arbiter, any node may start a transaction or trigger a bus reset, and isochronous timing depends on cycle-start packets. Every node's misbehaviour is this driver's
 *    problem, which is why it needs six workarounds that USB's controllers do not.
 * 7. Two of the four bus topologies here are peer-to-peer - 1394 and InfiniBand - and both carry noticeably more fault tolerance than the master/slave ones. Topology decides
 *    complexity.
 * 8. And the retirement note can be completed: 1394 was abandoned for two reasons at once, DMA attacks and USB 3.0 with Thunderbolt taking its role - so this joins pcmcia as the
 *    second case in this project of multiple simultaneous causes. Technologies rarely die of one thing.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The OHCI register set.
 *  - Isochronous transfer.
 *  - Configuration ROM parsing.
 *  - Cycle timing.
 *  - The chip-specific workarounds.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared from the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define FW_POOL_TAG 0x34393331u   /* '1394' */
#define FW_MAX_NODES 8
#define FW_QUADLET 4              /* 1394's four-byte unit */

/* Observed strings, including the misspelled switch (sic). */
static const WCHAR g_BusName[] = L"1394 Bus";
static const WCHAR g_IdPrefix[] = L"V1394\\";
static const WCHAR g_DeviceName[] = L"\\Device\\1394BUS";
static const WCHAR g_DosName[] = L"\\DosDevices\\1394BUS";
static const WCHAR g_ValueDisableGenCount[] = L"DisableGenerationCountCompare";
static const WCHAR g_ValueQuadletReads[] = L"UseQuadletReadsForEnumeration";
static const WCHAR g_ValueEnumerateIp1394[] = L"EnumerateIP1394";
static const WCHAR g_ValueGapCount[] = L"EnableGapCountOptimization";
static const WCHAR g_ValuePersistentCycle[] = L"EnablePersistentCycleStarts";
static const WCHAR g_ValueLabelBitmap[] = L"EnabletLabelBitmap";   /* sic: Enablet */

/* How a node's ROM can be read; not all silicon supports the fast path. */
typedef enum _FW_READ_MODE {
    FwReadBlock = 0,                /* what the specification permits */
    FwReadQuadlet                   /* four bytes at a time, for broken chipsets */
} FW_READ_MODE;

typedef struct _FW_NODE {
    ULONG       NodeId;
    ULONG64     Eui64;
    ULONG       ConfigRomLength;
    ULONG       Reads;
    ULONG       BusResets;
    BOOLEAN     IsochronousCapable;
    BOOLEAN     IpOverFirewire;
    BOOLEAN     Enumerated;
} FW_NODE, *PFW_NODE;

typedef struct _FW_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    FW_NODE         Nodes[FW_MAX_NODES];
    ULONG           NodeCount;
    FW_READ_MODE    ReadMode;
    ULONG           BusResetCount;      /* any node's arrival or departure resets the whole bus */
    ULONG           GenerationMismatches;
    ULONG           QuadletFallbacks;
    ULONG           GrokCount;
    ULONG           IsochronousTransfers;
    BOOLEAN         CompareGenerationCount;
    BOOLEAN         PersistentCycleStarts;
    EX_RUNDOWN_REF  Rundown;
} FW_STATE, *PFW_STATE;

static FW_STATE g_Fw;

/* ------------------------------------------------------------------ */
/* Enumeration                                                       */
/* ------------------------------------------------------------------ */

/*
 * There is no enumeration phase on a peer-to-peer bus: each node is discovered by reading its configuration ROM, and some chipsets fail block reads so four-byte quadlet reads
 * have to be used instead. The fallback is counted because it costs several times the transactions.
 * GAP: the OHCI DMA descriptors and the ROM parse.
 */
static NTSTATUS
FwEnumerateNode(_Inout_ PFW_STATE State, _In_ ULONG64 Eui64, _In_ ULONG RomLength,
                _In_ BOOLEAN BlockReadWorks, _Out_ PULONG NodeId)
{
    KIRQL irql;
    PFW_NODE node;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->NodeCount >= FW_MAX_NODES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    node = &State->Nodes[State->NodeCount++];
    RtlZeroMemory(node, sizeof(*node));
    node->NodeId = State->NodeCount - 1;
    node->Eui64 = Eui64;
    node->ConfigRomLength = RomLength;

    if (BlockReadWorks) {
        /* One transaction for the whole ROM. */
        State->ReadMode = FwReadBlock;
        node->Reads = 1;
    } else {
        /* The slow path: one transaction per quadlet, because the chipset cannot do better. */
        State->ReadMode = FwReadQuadlet;
        node->Reads = RomLength / FW_QUADLET;
        State->QuadletFallbacks++;
        (VOID)g_ValueQuadletReads;
    }
    node->Enumerated = TRUE;
    *NodeId = node->NodeId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_BusName;
    (VOID)g_IdPrefix;
    (VOID)g_DeviceName;
    (VOID)g_DosName;
    (VOID)g_ValueDisableGenCount;
    (VOID)g_ValueLabelBitmap;
    return STATUS_SUCCESS;
}

/*
 * A bus reset invalidates every node's state at once, because the topology may have changed completely - one node arriving or leaving reorganises the whole bus, which is the
 * structural difference from USB.
 */
static VOID
FwOnBusReset(_Inout_ PFW_STATE State, _In_ ULONG NewGeneration)
{
    ULONG i;

    State->BusResetCount++;

    for (i = 0; i < State->NodeCount; i++) {
        State->Nodes[i].BusResets++;
        if (State->CompareGenerationCount && NewGeneration != State->BusResetCount) {
            /* Some chipsets report the generation unreliably, hence the switch to stop comparing it. */
            State->GenerationMismatches++;
            continue;
        }
        State->Nodes[i].Enumerated = FALSE;    /* must be rediscovered */
    }
}

/* ------------------------------------------------------------------ */
/* Isochronous                                                       */
/* ------------------------------------------------------------------ */

/*
 * Isochronous transfer depends on cycle-start packets, and keeping the cycle going across a reset is what EnablePersistentCycleStarts is about - audio and video need the cadence
 * to survive topology changes.
 */
static NTSTATUS
FwStartIsochronous(_Inout_ PFW_STATE State, _In_ ULONG NodeId, _In_ BOOLEAN CycleStartRunning)
{
    ULONG i;

    for (i = 0; i < State->NodeCount; i++) {
        PFW_NODE node = &State->Nodes[i];

        if (node->NodeId != NodeId) {
            continue;
        }
        if (!node->IsochronousCapable) {
            return STATUS_UNSUCCESSFUL;     /* the node does not offer isochronous channels */
        }
        if (!CycleStartRunning && State->PersistentCycleStarts) {
            /* Ask for the cycle to be started and kept running. */
            State->GrokCount++;
            (VOID)g_ValuePersistentCycle;
        }
        node->IsochronousCapable = TRUE;
        State->IsochronousTransfers++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

static VOID
FwLoadOptions(_Inout_ PFW_STATE State, _In_ BOOLEAN CompareGeneration,
              _In_ BOOLEAN PersistentCycle, _In_ BOOLEAN EnumerateIp1394)
{
    State->CompareGenerationCount = CompareGeneration;
    State->PersistentCycleStarts = PersistentCycle;
    if (EnumerateIp1394) {
        /* IP over 1394 devices are optional to enumerate. */
        (VOID)g_ValueEnumerateIp1394;
    }
    (VOID)g_ValueGapCount;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
FwPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG nodeA = 0;
    ULONG nodeB = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Fw, sizeof(g_Fw));
    KeInitializeSpinLock(&g_Fw.Lock);
    ExInitializeRundownProtection(&g_Fw.Rundown);
    FwLoadOptions(&g_Fw, FALSE, TRUE, TRUE);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Fw.Self = deviceObject;

    /* One node with working block reads, one that needs the quadlet fallback, then a bus reset invalidates both. */
    (VOID)FwEnumerateNode(&g_Fw, 0x0800460000001234ULL, 1024, TRUE, &nodeA);
    (VOID)FwEnumerateNode(&g_Fw, 0x0800460000005678ULL, 1024, FALSE, &nodeB);
    g_Fw.Nodes[nodeB].IsochronousCapable = TRUE;
    (VOID)FwStartIsochronous(&g_Fw, nodeB, FALSE);
    FwOnBusReset(&g_Fw, 1);

    /* The OHCI registers, the DMA descriptors and the ROM parser are GAPs: the 1394 headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = FwPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = FwPassThrough;
    return STATUS_SUCCESS;
}
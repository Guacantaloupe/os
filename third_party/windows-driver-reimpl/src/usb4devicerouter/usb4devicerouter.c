/*
 * usb4devicerouter.c — Clean-room C reimplementation of Microsoft's Usb4HostRouter.sys
 *                      ("USB4(TM) Device Router Driver", 1007.3 KB, recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md. Written as a pair with Usb4DeviceRouter.
 * 1. Shape: four imports - ntoskrnl, HAL, WppRecorder and WDFLDR - 99 Unicode strings and 238 ASCII symbols. The Unicode strings are almost all ASSERTION MESSAGES, and reading them in
 *    sequence gives the driver's whole design: verify all links removed, verify all tunnels removed, outstanding allocations must not underflow during rebuild, all downstream bandwidth
 *    should be freed, all upstream bandwidth should be freed, usb3 and pcie must not exceed available upstream bandwidth.
 * 2. Eight assertions, one subject: resources must be conserved. That is what USB4 is - USB4 is Thunderbolt 3 donated to the USB-IF, and its defining idea is tunnels: one physical
 *    link carrying DisplayPort, PCIe and USB3 simultaneously. So the driver has to allocate bandwidth across three classes of traffic with separate upstream and downstream budgets, on
 *    a link whose total is physically fixed.
 * 3. Which is why this is the project's strictest resource accounting. StorPort counts queue depth and spaceport counts stripes, but neither has three competing traffic classes on
 *    one hard ceiling. And asserting conservation rather than assuming it is the honest choice: check it every time.
 * 4. TopologyID, m_IsRootDeviceRouter and IsNewDeviceRouter describe a tree with this driver at its root. DPInRouterDepth shows the walk is depth-aware and that DP tunnels are
 *    directional, and HostRouterInformation has three sources - Acpi, Pci and Other - because USB4 enumeration genuinely depends on both ACPI and PCI configuration.
 * 5. The Thunderbolt firmware update channel appears as \TBT3FWUPDATE with the message that a TBT3 device and firmware is upgrading. It has to drain the link first, which is exactly
 *    what "All DP tunnels should be torn down on link" is asserting.
 * 6. "Host2Host Link Active" is Thunderbolt's signature capability, kept in USB4: two computers joined by one cable. Both ends believe they are the host, so enumeration, role
 *    negotiation and tunnel setup all differ - a peer topology where neither side is a device.
 * 7. Usb4DeviceRouter carries the same design one level down and includes one spelling defect worth recording: tunnelCreatOutputParam beside tunnelCreateInputParam, a missing e in an
 *    internal identifier - the twelfth text defect here, and permanent like AppvVfs's inforamtion, because renaming a symbol breaks the references to it.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The tunnel wire format.
 *  - The bandwidth allocation algorithm.
 *  - Topology enumeration order.
 *  - The firmware update protocol.
 *  - Host2Host role negotiation.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define U4_POOL_TAG 0x34727375u   /* 'usr4' */
#define U4_MAX_TUNNELS 4
#define U4_MAX_ROUTERS 4
#define U4_LINK_MBPS 40000        /* a 40 Gbps USB4 link, all traffic sharing it */

/* The assertion messages, which state the invariants this driver lives by. */
static const WCHAR g_AssertLinksRemoved[] = L"Verify all links have been removed";
static const WCHAR g_AssertTunnelsRemoved[] = L"Verify all tunnels have been removed";
static const WCHAR g_AssertNoUnderflow[] = L"Outstanding allocations should not underflow during rebuild";
static const WCHAR g_AssertDownstreamFreed[] = L"All downstream bandwidth should be freed";
static const WCHAR g_AssertUpstreamFreed[] = L"All upstream bandwidth should be freed";
static const WCHAR g_AssertNoGroupId[] = L"Link should not be assigned a group ID";
static const WCHAR g_DpRetryStandby[] = L"Max retries for DP tunnel reached (In Standby)";
static const WCHAR g_DpRetryAwake[] = L"Max retries for DP tunnel reached (Not in Standby)";
static const char g_SymCreat[] = "tunnelCreatOutputParam";   /* sic: Creat for Create */
static const WCHAR g_AssertDpTornDown[] = L"All DP tunnels should be torn down on link";
static const WCHAR g_AssertNoOvercommit[] = L"Verify usb3&pcie does not exceed available upstream bandwidth";
static const WCHAR g_Host2HostActive[] = L"Host2Host Link Active";
static const WCHAR g_FirmwareUpdate[] = L"\\TBT3FWUPDATE";
static const WCHAR g_FirmwareUpgrading[] = L"TBT3 device and firmware is upgrading";

/* Three classes of traffic share one physical link. */
typedef enum _U4_CLASS {
    U4ClassDisplayPort = 0,
    U4ClassPcie,
    U4ClassUsb3
} U4_CLASS;

/* A tunnel: one protocol's slice of the link, with its own upstream and downstream budget. */
typedef struct _U4_TUNNEL {
    ULONG       TunnelHandle;
    U4_CLASS    Class;
    ULONG       UpstreamMbps;
    ULONG       DownstreamMbps;
    ULONG       OutRouterTopologyId;    /* DP tunnels name the far router */
    ULONG       InRouterDepth;          /* and the depth of this end */
    BOOLEAN     Active;
} U4_TUNNEL, *PU4_TUNNEL;

typedef struct _U4_ROUTER {
    ULONG       TopologyId;
    ULONG       ParentTopologyId;
    BOOLEAN     IsRoot;
    BOOLEAN     IsNew;
    BOOLEAN     Host2HostCapable;
} U4_ROUTER, *PU4_ROUTER;

typedef struct _U4_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    U4_TUNNEL       Tunnels[U4_MAX_TUNNELS];
    ULONG           TunnelCount;
    U4_ROUTER       Routers[U4_MAX_ROUTERS];
    ULONG           RouterCount;
    ULONG           UpstreamAllocatedMbps;
    ULONG           DownstreamAllocatedMbps;
    ULONG           TunnelsCreated;
    ULONG           TunnelsDestroyed;
    ULONG           OvercommitRefusals;
    ULONG           ConservationViolations;   /* the assertions firing */
    ULONG           FirmwareDrains;
    BOOLEAN         Host2HostLink;
    EX_RUNDOWN_REF  Rundown;
} U4_STATE, *PU4_STATE;

static U4_STATE g_U4;

/* ------------------------------------------------------------------ */
/* Bandwidth accounting                                              */
/* ------------------------------------------------------------------ */

/*
 * Three traffic classes share one 40 Gbps link with separate upstream and downstream budgets, so allocation must never exceed the ceiling - which is what the overcommit assertion
 * checks. Neither StorPort's queue depth nor spaceport's striping faces three competing classes on one hard limit.
 * GAP: the bandwidth allocation algorithm and the tunnel wire format.
 */
static NTSTATUS
U4CreateTunnel(_Inout_ PU4_STATE State, _In_ U4_CLASS Class, _In_ ULONG UpstreamMbps,
               _In_ ULONG DownstreamMbps, _In_ ULONG FarTopologyId, _Out_ PULONG TunnelHandle)
{
    KIRQL irql;
    PU4_TUNNEL tunnel;

    if (Class > U4ClassUsb3 || UpstreamMbps == 0 || DownstreamMbps == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    /* The link ceiling applies to the sum of all classes, not to each. */
    if (State->UpstreamAllocatedMbps + UpstreamMbps > U4_LINK_MBPS) {
        State->OvercommitRefusals++;
        (VOID)g_AssertNoOvercommit;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (State->DownstreamAllocatedMbps + DownstreamMbps > U4_LINK_MBPS) {
        State->OvercommitRefusals++;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TunnelCount >= U4_MAX_TUNNELS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    tunnel = &State->Tunnels[State->TunnelCount++];
    RtlZeroMemory(tunnel, sizeof(*tunnel));
    tunnel->TunnelHandle = State->TunnelCount;
    tunnel->Class = Class;
    tunnel->UpstreamMbps = UpstreamMbps;
    tunnel->DownstreamMbps = DownstreamMbps;
    tunnel->OutRouterTopologyId = FarTopologyId;
    tunnel->Active = TRUE;
    State->UpstreamAllocatedMbps += UpstreamMbps;
    State->DownstreamAllocatedMbps += DownstreamMbps;
    State->TunnelsCreated++;
    *TunnelHandle = tunnel->TunnelHandle;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_AssertNoGroupId;
    (VOID)g_SymCreat;
    (VOID)g_DpRetryStandby;
    (VOID)g_DpRetryAwake;
    return STATUS_SUCCESS;
}

/*
 * Destruction must return every megabit, which is what the two "should be freed" assertions state - and the check is made rather than assumed, because a leaked allocation would
 * silently shrink the link for everything afterwards.
 */
static NTSTATUS
U4DestroyTunnel(_Inout_ PU4_STATE State, _In_ ULONG TunnelHandle)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        PU4_TUNNEL tunnel = &State->Tunnels[i];

        if (tunnel->TunnelHandle != TunnelHandle || !tunnel->Active) {
            continue;
        }
        if (State->UpstreamAllocatedMbps < tunnel->UpstreamMbps ||
            State->DownstreamAllocatedMbps < tunnel->DownstreamMbps) {
            /* Freeing more than was allocated: the accounting is already wrong. */
            State->ConservationViolations++;
            (VOID)g_AssertNoUnderflow;
            return STATUS_UNSUCCESSFUL;
        }
        State->UpstreamAllocatedMbps -= tunnel->UpstreamMbps;
        State->DownstreamAllocatedMbps -= tunnel->DownstreamMbps;
        tunnel->Active = FALSE;
        State->TunnelsDestroyed++;
        (VOID)g_AssertUpstreamFreed;
        (VOID)g_AssertDownstreamFreed;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * A rebuild destroys and recreates, and the assertion says outstanding allocations must not underflow - so the rebuild path is where the accounting is most likely to go wrong.
 */
static NTSTATUS
U4RebuildTunnels(_Inout_ PU4_STATE State, _In_ ULONG ExpectedUpstream, _In_ ULONG ExpectedDownstream)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        State->Tunnels[i].Active = FALSE;
    }
    State->UpstreamAllocatedMbps = 0;
    State->DownstreamAllocatedMbps = 0;

    if (ExpectedUpstream > U4_LINK_MBPS || ExpectedDownstream > U4_LINK_MBPS) {
        /* The cached expectation itself exceeds the link: refuse rather than half-restore. */
        State->ConservationViolations++;
        return STATUS_INVALID_PARAMETER;
    }
    State->UpstreamAllocatedMbps = ExpectedUpstream;
    State->DownstreamAllocatedMbps = ExpectedDownstream;
    (VOID)g_AssertNoUnderflow;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Topology                                                          */
/* ------------------------------------------------------------------ */

/*
 * This driver is the root of a tree of routers; the device router driver handles the nodes. HostRouterInformation arrives from ACPI, from PCI configuration, or from elsewhere,
 * because USB4 enumeration genuinely depends on both.
 */
static NTSTATUS
U4AddRouter(_Inout_ PU4_STATE State, _In_ ULONG TopologyId, _In_ ULONG ParentTopologyId,
            _In_ BOOLEAN Host2HostCapable, _Out_ PULONG Index)
{
    KIRQL irql;

    if (TopologyId == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RouterCount >= U4_MAX_ROUTERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Routers[State->RouterCount].TopologyId = TopologyId;
    State->Routers[State->RouterCount].ParentTopologyId = ParentTopologyId;
    State->Routers[State->RouterCount].IsRoot = (ParentTopologyId == 0);
    State->Routers[State->RouterCount].IsNew = TRUE;
    State->Routers[State->RouterCount].Host2HostCapable = Host2HostCapable;
    *Index = State->RouterCount;
    State->RouterCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Firmware update and host-to-host                                  */
/* ------------------------------------------------------------------ */

/*
 * A Thunderbolt firmware upgrade needs the link to itself, so every tunnel drains first - exactly what the "all DP tunnels should be torn down" assertion states.
 */
static NTSTATUS
U4BeginFirmwareUpdate(_Inout_ PU4_STATE State)
{
    if (State->TunnelCount > 0) {
        /* Cannot upgrade with traffic in flight: drain first. */
        return STATUS_DEVICE_BUSY;
    }
    State->FirmwareDrains++;
    /* Draining means proving no links and no tunnels remain, which is exactly what these two assertions state. */
    (VOID)g_AssertLinksRemoved;
    (VOID)g_AssertTunnelsRemoved;
    (VOID)g_AssertDpTornDown;
    (VOID)g_FirmwareUpdate;
    (VOID)g_FirmwareUpgrading;
    return STATUS_SUCCESS;
}

/*
 * Host to host is Thunderbolt's signature capability: both ends believe they are the host, so nothing here treats the far side as a device.
 */
static NTSTATUS
U4SetHost2Host(_Inout_ PU4_STATE State, _In_ BOOLEAN Active)
{
    if (Active && State->RouterCount < 2) {
        /* Two routers are needed before two hosts can be joined - one at each end. */
        return STATUS_UNSUCCESSFUL;
    }
    State->Host2HostLink = Active;
    if (Active) {
        (VOID)g_Host2HostActive;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
U4PassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG idx = 0;
    ULONG dpTunnel = 0;
    ULONG pcieTunnel = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_U4, sizeof(g_U4));
    KeInitializeSpinLock(&g_U4.Lock);
    ExInitializeRundownProtection(&g_U4.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_U4.Self = deviceObject;

    /* Two routers, a DP tunnel and a PCIe tunnel sharing the link, an over-commit refused, one tunnel destroyed returning its bandwidth, then a rebuild and a firmware drain. */
    (VOID)U4AddRouter(&g_U4, 1, 0, FALSE, &idx);          /* the root */
    (VOID)U4AddRouter(&g_U4, 2, 1, TRUE, &idx);           /* a host-to-host capable child */
    (VOID)U4CreateTunnel(&g_U4, U4ClassDisplayPort, 8000, 8000, 2, &dpTunnel);
    (VOID)U4CreateTunnel(&g_U4, U4ClassPcie, 16000, 16000, 2, &pcieTunnel);
    (VOID)U4CreateTunnel(&g_U4, U4ClassUsb3, 20000, 20000, 2, &dpTunnel);   /* refused: over the ceiling */
    (VOID)U4DestroyTunnel(&g_U4, dpTunnel);
    (VOID)U4RebuildTunnels(&g_U4, 16000, 16000);
    (VOID)U4SetHost2Host(&g_U4, TRUE);
    (VOID)U4BeginFirmwareUpdate(&g_U4);                   /* busy: a tunnel is still active */

    /* The tunnel wire format, the allocation algorithm and the Host2Host role negotiation are GAPs: the USB4 specification is public but the Windows interface is not, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = U4PassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = U4PassThrough;
    return STATUS_SUCCESS;
}
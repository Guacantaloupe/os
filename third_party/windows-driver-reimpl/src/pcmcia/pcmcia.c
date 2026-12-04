/*
 * pcmcia.c — Clean-room C reimplementation of Microsoft's pcmcia.sys
 *             ("PCMCIA Bus Driver", 175 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "PCMCIA Bus Driver"; two DLLs - ntoskrnl and HAL. Strings include "Pcmcia Arbiter", three AttributeMemory
 *    values, a set of Isa-versus-Pci IRQ routing switches and ForcePolledMode.
 * 2. PCMCIA dates from 1990: credit-card-sized expansion for laptops, through Type I and II, Type III and finally CardBus, which was
 *    PCI-like and 32-bit. So one driver must handle both the 16-bit ISA-style generation and the 32-bit PCI-style one - which is exactly
 *    why it carries routing for both interrupt architectures.
 * 3. "Pcmcia Arbiter" names the core duty. A PC card demands an IRQ, memory windows and I/O windows, all scarce, so the driver contains
 *    an arbiter that divides them among inserted cards. That makes it the oldest member of this project's resource-arbitration family -
 *    PCMCIA in the 1990s, ataport's master/slave locking in the 2000s, i8042prt's serialisation, and the ACPI-era RESOURCE_HUB.
 * 4. The Isa/Pci routing group is the most technical part. A PC has two interrupt architectures - the 8259 PIC carrying IRQ 0 to 15, and
 *    APIC/MSI - and which one a PCMCIA slot can reach depends on how the laptop was wired. So the driver detects and configures the route,
 *    down to IrqRouteToPciLocation for which pin or table entry. DisableIsaToPciRouting is the escape hatch for a misrouted configuration
 *    that produces an interrupt storm, and IsaIrqRescanComplete records that ISA IRQs were rescanned - which they must be, because
 *    hotplugging a card can change them. Two generations of interrupt architecture coexisting.
 * 5. The three AttributeMemory values expose PCMCIA's unusual memory model. A card has Common Memory for data, I/O space for registers,
 *    and Attribute Memory holding the CIS - the Card Information Structure, which says what the card is and what it needs. That window has
 *    to be mapped into system memory, and windows are as scarce as IRQs, so the arbiter divides those too. It is the earliest form of
 *    device self-description in this project: PCMCIA's CIS in 1990, PCI configuration space in 1992, USB descriptors in 1996, ACPI _CRS
 *    after that.
 * 6. ForcePolledMode exists precisely because the routing above can fail. Polling is slow but always works, so it is the last resort when
 *    interrupts will not - the same instinct as i8042prt's polling iterations and parport's fallback to the slowest mode that always
 *    works. Always keep a slow road that is certain.
 * 7. PCMCIA's fate is worth recording as a fifth shape of retirement: it was replaced twice. USB and ExpressCard killed PC Card, and then
 *    USB-C and Thunderbolt killed ExpressCard. Two generations of laptop expansion slot went extinct in sequence, and this driver survives
 *    only for old hardware - which says more about the lifecycle of an interface standard than a single retirement would.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The PCMCIA controller registers.
 *  - CIS parsing.
 *  - The arbitration algorithm.
 *  - Interrupt routing detection.
 *  - Hotplug timing.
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

#define PC_POOL_TAG 0x636d6370u   /* 'pcmc' */
#define PC_MAX_SOCKETS 2
#define PC_TOTAL_IRQS 8
#define PC_TOTAL_WINDOWS 4

/* Which interrupt architecture the slot's IRQ reaches. */
typedef enum _PC_IRQ_ROUTE {
    PcRouteIsa = 0,                 /* the 8259 PIC, IRQ 0-15 */
    PcRoutePci,                     /* APIC or an MSI route */
    PcRoutePolled                   /* interrupts unreliable: poll instead */
} PC_IRQ_ROUTE;

/* Observed strings. */
static const WCHAR g_ArbiterName[] = L"Pcmcia Arbiter";
static const WCHAR g_ValueForcedIntMask[] = L"ForcedInterruptMask";
static const WCHAR g_ValueFilterIntMask[] = L"FilterInterruptMask";
static const WCHAR g_ValueAttrLow[] = L"AttributeMemoryLow";
static const WCHAR g_ValueAttrHigh[] = L"AttributeMemoryHigh";
static const WCHAR g_ValueAttrSize[] = L"AttributeMemorySize";
static const WCHAR g_ValuePowerPolicy[] = L"PowerPolicy";
static const WCHAR g_ValueForceWake[] = L"ForceControllerDeviceWake";
static const WCHAR g_ValueForcePolled[] = L"ForcePolledMode";
static const WCHAR g_ValueDisableIsaPci[] = L"DisableIsaToPciRouting";
static const WCHAR g_ValueIsaRescan[] = L"IsaIrqRescanComplete";
static const WCHAR g_ValueIrqToPciLocation[] = L"IrqRouteToPciLocation";

typedef struct _PC_SOCKET {
    ULONG       SocketIndex;
    PC_IRQ_ROUTE Route;
    ULONG       Irq;
    ULONG       AttributeMemoryLow;
    ULONG       AttributeMemoryHigh;
    ULONG       SlotPower;
    ULONG       CardsInserted;
    BOOLEAN     Occupied;
    BOOLEAN     CisRead;
} PC_SOCKET, *PPC_SOCKET;

typedef struct _PC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PC_SOCKET       Sockets[PC_MAX_SOCKETS];
    ULONG           SocketCount;
    ULONG           IrqsInUse;
    ULONG           WindowsInUse;
    ULONG           ArbitrationFailures;    /* no IRQ or no window left */
    ULONG           RoutingChanges;
    ULONG           Rescans;
    BOOLEAN         IsaToPciRoutingEnabled;
    BOOLEAN         ForcePolled;
    EX_RUNDOWN_REF  Rundown;
} PC_STATE, *PPC_STATE;

static PC_STATE g_Pc;

/* ------------------------------------------------------------------ */
/* Arbitration                                                       */
/* ------------------------------------------------------------------ */

/*
 * The arbiter hands out what is scarce: an IRQ and a memory window for the card's Attribute Memory, where the CIS lives and says what the
 * card needs. When either runs out the card cannot be used, and that failure is counted rather than hidden.
 * GAP: the real arbitration and the CIS parse.
 */
static NTSTATUS
PcArbitrate(_Inout_ PPC_STATE State, _In_ ULONG SocketIndex, _Out_ PULONG AssignedIrq)
{
    ULONG i;

    for (i = 0; i < State->SocketCount; i++) {
        PPC_SOCKET socket = &State->Sockets[i];

        if (socket->SocketIndex != SocketIndex) {
            continue;
        }
        if (State->IrqsInUse >= PC_TOTAL_IRQS) {
            State->ArbitrationFailures++;
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        if (State->WindowsInUse >= PC_TOTAL_WINDOWS) {
            State->ArbitrationFailures++;
            return STATUS_INSUFFICIENT_RESOURCES;   /* no window for Attribute Memory */
        }

        State->IrqsInUse++;
        State->WindowsInUse++;
        socket->Irq = State->IrqsInUse;              /* the next free line, abstracted */
        socket->AttributeMemoryLow = 0x000D0000 + (State->WindowsInUse * 0x1000);
        socket->AttributeMemoryHigh = socket->AttributeMemoryLow + 0xFFF;
        socket->Occupied = TRUE;
        socket->CardsInserted++;

        *AssignedIrq = socket->Irq;
        (VOID)g_ArbiterName;
        (VOID)g_ValueAttrLow;
        (VOID)g_ValueAttrHigh;
        (VOID)g_ValueAttrSize;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
PcReleaseSocket(_Inout_ PPC_STATE State, _In_ ULONG SocketIndex)
{
    ULONG i;

    for (i = 0; i < State->SocketCount; i++) {
        PPC_SOCKET socket = &State->Sockets[i];

        if (socket->SocketIndex != SocketIndex || !socket->Occupied) {
            continue;
        }
        socket->Occupied = FALSE;
        socket->CisRead = FALSE;
        if (State->IrqsInUse > 0) {
            State->IrqsInUse--;
        }
        if (State->WindowsInUse > 0) {
            State->WindowsInUse--;
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Interrupt routing                                                 */
/* ------------------------------------------------------------------ */

/*
 * Two interrupt architectures exist and which one a slot reaches depends on the laptop's wiring. Getting this wrong produces an interrupt
 * storm, which is what DisableIsaToPciRouting exists to escape - and if even that fails, polling always works.
 * GAP: the routing table and the storm detection.
 */
static NTSTATUS
PcSetIrqRoute(_Inout_ PPC_STATE State, _In_ ULONG SocketIndex, _In_ PC_IRQ_ROUTE Route)
{
    ULONG i;

    if (Route > PcRoutePolled) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->SocketCount; i++) {
        PPC_SOCKET socket = &State->Sockets[i];

        if (socket->SocketIndex != SocketIndex) {
            continue;
        }
        if (Route == PcRoutePci && !State->IsaToPciRoutingEnabled) {
            return STATUS_UNSUCCESSFUL;     /* routing disabled: stay where we are */
        }
        if (Route == PcRoutePolled) {
            State->ForcePolled = TRUE;
            (VOID)g_ValueForcePolled;
        }
        socket->Route = Route;
        State->RoutingChanges++;
        (VOID)g_ValueIrqToPciLocation;
        (VOID)g_ValueDisableIsaPci;
        (VOID)g_ValueForcedIntMask;
        (VOID)g_ValueFilterIntMask;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * A rescan is necessary because inserting or removing a card can change which ISA IRQs are in use - so the picture the driver had is stale
 * by definition after a hotplug.
 */
static VOID
PcRescanIsa(_Inout_ PPC_STATE State)
{
    State->Rescans++;
    (VOID)g_ValueIsaRescan;
}

/* ------------------------------------------------------------------ */
/* Sockets                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS
PcAddSocket(_Inout_ PPC_STATE State, _In_ ULONG SlotPower, _Out_ PULONG SocketIndex)
{
    KIRQL irql;
    PPC_SOCKET socket;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SocketCount >= PC_MAX_SOCKETS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    socket = &State->Sockets[State->SocketCount++];
    RtlZeroMemory(socket, sizeof(*socket));
    socket->SocketIndex = State->SocketCount;
    socket->SlotPower = SlotPower;
    socket->Route = PcRouteIsa;         /* the conservative default */
    KeReleaseSpinLock(&State->Lock, irql);

    *SocketIndex = socket->SocketIndex;
    (VOID)g_ValuePowerPolicy;
    (VOID)g_ValueForceWake;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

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
    ULONG socketIndex = 0;
    ULONG assignedIrq = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pc, sizeof(g_Pc));
    KeInitializeSpinLock(&g_Pc.Lock);
    ExInitializeRundownProtection(&g_Pc.Rundown);
    g_Pc.IsaToPciRoutingEnabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pc.Self = deviceObject;

    /* A socket takes an IRQ and a window, the card's CIS is read, then the card is removed and the resources returned. */
    (VOID)PcAddSocket(&g_Pc, 33, &socketIndex);
    (VOID)PcArbitrate(&g_Pc, socketIndex, &assignedIrq);
    (VOID)PcSetIrqRoute(&g_Pc, socketIndex, PcRoutePci);
    PcRescanIsa(&g_Pc);
    PcReleaseSocket(&g_Pc, socketIndex);

    /* The controller registers, CIS parsing and routing detection are GAPs: the PCMCIA headers are not in this header set, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PcPassThrough;
    return STATUS_SUCCESS;
}
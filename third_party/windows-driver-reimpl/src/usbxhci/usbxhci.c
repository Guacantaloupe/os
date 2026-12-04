/*
 * usbxhci.c — Clean-room C reimplementation of Microsoft's usbxhci.sys
 *              ("USB XHCI Driver", 791 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB XHCI Driver"; 791 KB, the largest USB driver in this project; four
 *    DLLs - ntoskrnl, HAL, WppRecorder and WDFLDR.
 * 2. xHCI is the USB 3.x controller standard, and this driver covers every vendor's 3.0/3.1/3.2
 *    controller. It replaced three separate drivers - usbuhci, usbohci and usbehci - and it is where
 *    every USB device ultimately lands. Notably it is NOT a miniport: the specification is strict
 *    enough that one driver serves all controllers, which is the opposite of the StorPort and NDIS
 *    pattern.
 * 3. The string table is one of the densest hack lists here:
 *      SetMultiTTBitDuringConfigureEndpoint - a Transaction Translator makes USB 2.0 devices work
 *          behind a USB 3 port, and some controllers only accept the Multi-TT bit at a particular
 *          moment in endpoint configuration.
 *      DisableHCS0Idle - disables idle detection on the structural register.
 *      TestRunEsmInWorkItem - run event service in a work item, for testing.
 *      ControllerPnpReenumerationAttempted - a guard so re-enumeration cannot loop forever.
 *      the usbflags registry path, which appears for the second time in this project after usbhub:
 *          it is the USB stack's per-device quirk database, keyed by VID and PID.
 * 4. XHCI CommonBuffer and "XHCI Interrupter" name the two structures that matter. The common buffer
 *    is the DMA-visible memory holding the command ring and the event rings; there can be up to 1024
 *    interrupters, each with its own event ring, so that interrupts can be bound per CPU core and do
 *    not bounce between cores.
 * 5. The architectural contrast with the old drivers is exact: UHCI and OHCI use port I/O and frame
 *    lists, xHCI uses MMIO and rings. That is precisely the ATA-to-AHCI transition seen in atapi
 *    versus amdsata in this project - two interfaces, ten years apart, moving the same way.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full set of TRB types.
 *  - Command ring and event ring synchronisation.
 *  - Port state machine transitions.
 *  - The interrupter-to-CPU binding policy.
 *  - The exact trigger condition for each hack.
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

#define XH_POOL_TAG 0x68786378u   /* 'xcxh' */
#define XH_MAX_PORTS 8
#define XH_MAX_INTERRUPTERS 4
#define XH_RING_ENTRIES 32

/* Observed strings. */
static const WCHAR g_UsbFlagsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\usbflags";
static const WCHAR g_HardwareVerifierKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\usb\\HardwareVerifier";
static const WCHAR g_ValueReenumeration[] = L"ControllerPnpReenumerationAttempted";
static const WCHAR g_ValueMultiTt[] = L"SetMultiTTBitDuringConfigureEndpoint";
static const WCHAR g_ValueDisableHcs0Idle[] = L"DisableHCS0Idle";
static const WCHAR g_ValueEsmWorkItem[] = L"TestRunEsmInWorkItem";
static const WCHAR g_InterrupterTag[] = L"XHCI Interrupter";
static const WCHAR g_CommonBufferTag[] = L"XHCI CommonBuffer";

/* TRB types that this skeleton needs. The real set is far larger. */
typedef enum _XH_TRB_TYPE {
    XhTrbNormal = 1,
    XhTrbSetupStage = 2,
    XhTrbDataStage = 3,
    XhTrbStatusStage = 4,
    XhTrbLink = 6,
    XhTrbEnableSlot = 9,
    XhTrbAddressDevice = 11,
    XhTrbTransferEvent = 32,
    XhTrbCommandCompletion = 33
} XH_TRB_TYPE;

/* A Transfer Request Block: the unit everything in xHCI is described in. */
typedef struct _XH_TRB {
    ULONG64 Parameter;
    ULONG   Status;
    ULONG   Control;                /* includes the type in bits 10..15 and the cycle bit */
    BOOLEAN CycleBit;
} XH_TRB, *PXH_TRB;

/* One interrupter, bound to a CPU core. Each has its own event ring. */
typedef struct _XH_INTERRUPTER {
    ULONG   Index;
    XH_TRB  EventRing[XH_RING_ENTRIES];
    ULONG   EventIndex;
    ULONG   EventsHandled;
    BOOLEAN Bound;
} XH_INTERRUPTER, *PXH_INTERRUPTER;

typedef struct _XH_PORT {
    ULONG   PortNumber;
    ULONG   LinkState;              /* disabled, enabled, U0, U3 ... */
    ULONG   SpeedGbps;              /* 1.5, 12, 480, 5000, 10000 */
    BOOLEAN DevicePresent;
} XH_PORT, *PXH_PORT;

typedef struct _XH_CONTROLLER {
    PDEVICE_OBJECT      Self;
    KSPIN_LOCK          Lock;
    XH_TRB              CommandRing[XH_RING_ENTRIES];
    ULONG               CommandIndex;
    XH_INTERRUPTER      Interrupters[XH_MAX_INTERRUPTERS];
    ULONG               InterrupterCount;
    XH_PORT             Ports[XH_MAX_PORTS];
    ULONG               PortCount;
    ULONG               DoorbellsRung;
    ULONG               CommandsCompleted;
    ULONG               TrbsProcessed;
    BOOLEAN             MultiTtWorkaround;
    BOOLEAN             Hcs0IdleDisabled;
    BOOLEAN             ReenumerationAttempted;
    EX_RUNDOWN_REF      Rundown;
} XH_CONTROLLER, *PXH_CONTROLLER;

static XH_CONTROLLER g_Xh;

/* ------------------------------------------------------------------ */
/* Command ring                                                      */
/* ------------------------------------------------------------------ */

/*
 * Everything the driver asks of the controller is a TRB on the command ring, and nothing happens
 * until the doorbell is rung. The cycle bit is what tells hardware which entries are new - getting it
 * wrong makes the controller either reprocess old commands or ignore new ones.
 * GAP: the doorbell register write and the ring's physical address programming.
 */
static NTSTATUS
XhRingCommand(_Inout_ PXH_CONTROLLER State, _In_ XH_TRB_TYPE Type, _In_ ULONG64 Parameter)
{
    KIRQL irql;
    PXH_TRB trb;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->CommandIndex >= XH_RING_ENTRIES) {
        State->CommandIndex = 0;        /* the ring wraps */
    }
    trb = &State->CommandRing[State->CommandIndex++];
    RtlZeroMemory(trb, sizeof(*trb));
    trb->Parameter = Parameter;
    trb->Control = ((ULONG)Type << 10);
    trb->CycleBit = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    State->DoorbellsRung++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Event handling                                                    */
/* ------------------------------------------------------------------ */

/*
 * Events arrive on the interrupter's own ring. Because a controller can have up to 1024 interrupters,
 * each core can handle its own completions without taking a lock shared with every other core - which
 * is the whole point of the design.
 * GAP: the interrupter register programming and the MSI-X vector assignment.
 */
static NTSTATUS
XhSetupInterrupters(_Inout_ PXH_CONTROLLER State, _In_ ULONG Count)
{
    ULONG i;

    if (Count == 0 || Count > XH_MAX_INTERRUPTERS) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < Count; i++) {
        RtlZeroMemory(&State->Interrupters[i], sizeof(XH_INTERRUPTER));
        State->Interrupters[i].Index = i;
        State->Interrupters[i].Bound = TRUE;
        (VOID)g_InterrupterTag;
    }
    State->InterrupterCount = Count;
    return STATUS_SUCCESS;
}

static ULONG
XhDrainEvents(_Inout_ PXH_CONTROLLER State, _In_ ULONG InterrupterIndex)
{
    PXH_INTERRUPTER interrupter;
    ULONG handled = 0;

    if (InterrupterIndex >= State->InterrupterCount) {
        return 0;
    }
    interrupter = &State->Interrupters[InterrupterIndex];

    /* GAP: compare the event ring's producer index against our consumer index. */
    while (interrupter->EventIndex < XH_RING_ENTRIES &&
           interrupter->EventRing[interrupter->EventIndex].CycleBit) {
        interrupter->EventIndex++;
        interrupter->EventsHandled++;
        State->CommandsCompleted++;
        State->TrbsProcessed++;
        handled++;
    }
    return handled;
}

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

/*
 * Root ports are enumerated by reading each port's status and link state. A device appears only once
 * the port reaches the enabled state, and reading it too early gives a plausible but empty answer.
 * GAP: the port status register layout and the reset sequence.
 */
static NTSTATUS
XhEnumeratePorts(_Inout_ PXH_CONTROLLER State)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (!State->Ports[i].DevicePresent) {
            continue;
        }
        /* GAP: issue ENABLE_SLOT and ADDRESS_DEVICE for the device on this port. */
        (VOID)XhRingCommand(State, XhTrbEnableSlot, State->Ports[i].PortNumber);
    }

    (VOID)g_ValueReenumeration;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Workarounds                                                       */
/* ------------------------------------------------------------------ */

/*
 * Controller-specific patches. The Multi-TT one matters for USB 2.0 devices sitting behind a USB 3
 * port: some controllers only accept the bit during endpoint configuration, so setting it later
 * silently does nothing and the device runs at the wrong speed.
 */
static VOID
XhApplyWorkarounds(_Inout_ PXH_CONTROLLER State, _In_ ULONG VendorId, _In_ ULONG DeviceId)
{
    (VOID)VendorId;
    (VOID)DeviceId;

    State->MultiTtWorkaround = TRUE;
    State->Hcs0IdleDisabled = TRUE;

    (VOID)g_ValueMultiTt;
    (VOID)g_ValueDisableHcs0Idle;
    (VOID)g_ValueEsmWorkItem;
    (VOID)g_UsbFlagsKey;
    (VOID)g_HardwareVerifierKey;
    (VOID)g_CommonBufferTag;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
XhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Xh, sizeof(g_Xh));
    KeInitializeSpinLock(&g_Xh.Lock);
    ExInitializeRundownProtection(&g_Xh.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Xh.Self = deviceObject;

    XhApplyWorkarounds(&g_Xh, 0x8086, 0x9C31);   /* a typical Intel xHCI part */
    (VOID)XhSetupInterrupters(&g_Xh, 2);        /* one per core on a dual-core VM */

    /* Two root ports, one with a device, then slot allocation and event drain. */
    g_Xh.Ports[0].PortNumber = 1;
    g_Xh.Ports[0].DevicePresent = TRUE;
    g_Xh.Ports[0].SpeedGbps = 5000;
    g_Xh.Ports[1].PortNumber = 2;
    g_Xh.PortCount = 2;

    (VOID)XhEnumeratePorts(&g_Xh);
    g_Xh.Interrupters[0].EventRing[0].CycleBit = TRUE;
    (VOID)XhDrainEvents(&g_Xh, 0);

    /* The KMDF registration and the PCI interface are GAPs: wdf.h and the xHCI register map are not
     * in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = XhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = XhPassThrough;
    return STATUS_SUCCESS;
}
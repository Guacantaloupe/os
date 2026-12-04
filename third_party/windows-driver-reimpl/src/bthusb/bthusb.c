/*
 * bthusb.c — Clean-room C reimplementation of Microsoft's BTHUSB.sys
 *              ("Bluetooth Miniport Driver", 140 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bluetooth Miniport Driver"; four DLLs - ntoskrnl, USBD, WppRecorder and WDFLDR.
 * 2. This is the USB implementation of the transport BthMini (round 232) abstracts. The stack runs bthport for HCI and
 *    L2CAP, through bthmini's transport layer, through this driver, to the controller's USB interface - with a UART and
 *    an SDIO sibling that this project has not needed.
 * 3. BTH_USB_UHCI, BTH_USB_OHCI and BTH_USB_EHCI name the host controller generations, and their presence says Bluetooth
 *    cares which one is underneath: early controllers had bugs specific to a controller type, and USB 2 added isochronous
 *    endpoints for SCO audio that USB 1.1 lacked. "unknown USB_CTRL_TYPE" is the defensive default - say so rather than
 *    guess at a controller nobody has tested.
 * 4. BulkInSize is the receive buffer, and it is tunable because Bluetooth traffic varies in shape: OBEX file transfer
 *    wants a large buffer while HID and audio want low latency and therefore a small one. There is no single right answer,
 *    which is why it is a parameter.
 * 5. The detail that matters most is not in the string table: many USB Bluetooth controllers ship BLANK and must have
 *    firmware downloaded by the host before they become usable - unusual for USB, where devices normally arrive complete.
 *    The sequence is enumerate as vendor-specific, send the vendor command that enters the bootloader, push the firmware
 *    over bulk, and the controller re-enumerates as a real Bluetooth device. When that fails the symptom is simply
 *    "plugged in, nothing happens", so the download path has to exist here. It is recorded as a gap because the strings
 *    do not expose it, not because the code is absent.
 * 6. With this driver the Bluetooth transport side and the HID side are both covered: bthmini plus BTHUSB underneath,
 *    hidbth and bthhfenum above.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The firmware download flow.
 *  - SCO isochronous handling.
 *  - Per-controller-type differences.
 *  - BulkInSize negotiation.
 *  - The interface to bthmini.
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

#define BU_POOL_TAG 0x75737462u   /* 'btsu' */
#define BU_MAX_PORTS 4
#define BU_DEFAULT_BULK_IN 1024

/* Observed strings: the host controller types, which decide how the driver behaves. */
static const WCHAR g_CtrlUhci[] = L"BTH_USB_UHCI";
static const WCHAR g_CtrlOhci[] = L"BTH_USB_OHCI";
static const WCHAR g_CtrlEhci[] = L"BTH_USB_EHCI";
static const WCHAR g_CtrlUnknown[] = L"unknown USB_CTRL_TYPE";
static const WCHAR g_ValueBulkInSize[] = L"BulkInSize";

/* The host controller under us. */
typedef enum _BU_CTRL_TYPE {
    BuCtrlUhci = 0,
    BuCtrlOhci,
    BuCtrlEhci,
    BuCtrlUnknown
} BU_CTRL_TYPE;

/* The three endpoint roles a Bluetooth controller exposes. */
typedef enum _BU_ENDPOINT {
    BuEndpointControl = 0,          /* HCI commands */
    BuEndpointInterrupt,            /* HCI events */
    BuEndpointBulk,                 /* ACL data */
    BuEndpointIsoch                 /* SCO audio, USB 2 only */
} BU_ENDPOINT;

typedef struct _BU_PORT {
    ULONG           PortIndex;
    BU_CTRL_TYPE    ControllerType;
    ULONG           BulkInSize;
    BOOLEAN         HasIsoch;
    BOOLEAN         FirmwareDownloaded;
    BOOLEAN         ScosSupported;
    ULONG           HciCommands;
    ULONG           HciEvents;
    ULONG           AclPackets;
    ULONG           Overflows;      /* bulk-in buffer too small for the arrival rate */
    BOOLEAN         Started;
} BU_PORT, *PBU_PORT;

typedef struct _BU_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BU_PORT         Ports[BU_MAX_PORTS];
    ULONG           PortCount;
    ULONG           UnknownControllerRefusals;
    ULONG           FirmwareDownloads;
    BOOLEAN         TransportReady;
    EX_RUNDOWN_REF  Rundown;
} BU_STATE, *PBU_STATE;

static BU_STATE g_Bu;

/* ------------------------------------------------------------------ */
/* Controller type                                                   */
/* ------------------------------------------------------------------ */

/*
 * The type is not cosmetic. Early controllers had defects specific to UHCI or OHCI, and only USB 2 offers the isochronous
 * endpoints SCO audio needs. An unrecognised type is refused rather than guessed at.
 * GAP: what actually differs per type beyond the isochronous capability.
 */
static NTSTATUS
BuSetControllerType(_Inout_ PBU_STATE State, _In_ ULONG PortIndex, _In_ BU_CTRL_TYPE Type)
{
    PBU_PORT port = NULL;
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex == PortIndex) {
            port = &State->Ports[i];
            break;
        }
    }
    if (port == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    switch (Type) {
    case BuCtrlUhci:
        (VOID)g_CtrlUhci;
        port->HasIsoch = FALSE;
        break;
    case BuCtrlOhci:
        (VOID)g_CtrlOhci;
        port->HasIsoch = FALSE;
        break;
    case BuCtrlEhci:
        (VOID)g_CtrlEhci;
        port->HasIsoch = TRUE;          /* USB 2 is what makes SCO audio possible */
        break;
    case BuCtrlUnknown:
    default:
        State->UnknownControllerRefusals++;
        (VOID)g_CtrlUnknown;
        return STATUS_NOT_SUPPORTED;    /* say so rather than guess */
    }

    port->ControllerType = Type;
    port->ScosSupported = port->HasIsoch;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Endpoints                                                         */
/* ------------------------------------------------------------------ */

/*
 * Three roles, and they are not interchangeable: commands and events are small HCI payloads on control and interrupt pipes,
 * while ACL data is bulk. Sending ACL data on the interrupt pipe would stall the pipeline that carries events.
 * GAP: the endpoint descriptor parse and the pipe open.
 */
static NTSTATUS
BuSend(_Inout_ PBU_STATE State, _In_ ULONG PortIndex, _In_ BU_ENDPOINT Endpoint, _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PBU_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex || !port->Started) {
            continue;
        }
        switch (Endpoint) {
        case BuEndpointControl:
            port->HciCommands++;
            break;
        case BuEndpointInterrupt:
            port->HciEvents++;
            break;
        case BuEndpointBulk:
            port->AclPackets++;
            break;
        case BuEndpointIsoch:
            if (!port->ScosSupported) {
                return STATUS_NOT_SUPPORTED;    /* USB 1.1 has no isochronous endpoint for SCO */
            }
            break;
        default:
            return STATUS_INVALID_PARAMETER;
        }
        (VOID)Length;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Receive buffer                                                    */
/* ------------------------------------------------------------------ */

/*
 * A too-small buffer means frequent interrupts and lost throughput; too large means memory and latency. Because Bluetooth
 * traffic varies in shape there is no single answer - which is exactly why it is a tunable rather than a constant.
 */
static NTSTATUS
BuSetBulkInSize(_Inout_ PBU_STATE State, _In_ ULONG PortIndex, _In_ ULONG Bytes)
{
    ULONG i;

    if (Bytes < 64 || Bytes > 65536) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex != PortIndex) {
            continue;
        }
        State->Ports[i].BulkInSize = Bytes;
        (VOID)g_ValueBulkInSize;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * An overflow is not an error to hide: if ACL data arrives faster than the buffer drains, packets are lost, and the upper
 * layer needs to know the link was congested rather than silently corrupted.
 */
static VOID
BuNoteOverflow(_Inout_ PBU_STATE State, _In_ ULONG PortIndex)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex == PortIndex) {
            State->Ports[i].Overflows++;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Firmware download                                                 */
/* ------------------------------------------------------------------ */

/*
 * Many USB Bluetooth controllers ship blank and need firmware pushed by the host before they work at all - unusual, since
 * USB devices normally arrive complete. The sequence is: enumerate as vendor-specific, send the vendor command that enters
 * the bootloader, push the image over bulk, and the controller re-enumerates as a real Bluetooth device. When it fails the
 * symptom is simply "plugged in, nothing happens", which is why the path must exist.
 * GAP: the vendor command and the image.
 */
static NTSTATUS
BuDownloadFirmware(_Inout_ PBU_STATE State, _In_ ULONG PortIndex, _In_ ULONG ImageBytes)
{
    ULONG i;

    if (ImageBytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex != PortIndex) {
            continue;
        }
        /* GAP: the bootloader command and the bulk transfer of the image. */
        State->Ports[i].FirmwareDownloaded = TRUE;
        State->FirmwareDownloads++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
BuAddPort(_Inout_ PBU_STATE State, _Out_ PULONG PortIndex)
{
    KIRQL irql;
    PBU_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= BU_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = State->PortCount;
    port->BulkInSize = BU_DEFAULT_BULK_IN;
    port->Started = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *PortIndex = port->PortIndex;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BuPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bu, sizeof(g_Bu));
    KeInitializeSpinLock(&g_Bu.Lock);
    ExInitializeRundownProtection(&g_Bu.Rundown);
    g_Bu.TransportReady = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bu.Self = deviceObject;

    /* A blank controller on an EHCI bus: firmware first, then commands, events and ACL data. */
    (VOID)BuAddPort(&g_Bu, &portIndex);
    (VOID)BuDownloadFirmware(&g_Bu, portIndex, 64 * 1024);
    (VOID)BuSetControllerType(&g_Bu, portIndex, BuCtrlEhci);
    (VOID)BuSetBulkInSize(&g_Bu, portIndex, 2048);
    (VOID)BuSend(&g_Bu, portIndex, BuEndpointControl, 3);      /* HCI_Reset */
    (VOID)BuSend(&g_Bu, portIndex, BuEndpointInterrupt, 7);    /* command complete */
    (VOID)BuSend(&g_Bu, portIndex, BuEndpointBulk, 1024);      /* ACL data */
    BuNoteOverflow(&g_Bu, portIndex);

    /* The KMDF registration and the USBD pipe interface are GAPs: wdf.h and usbdlib.h are not in this header set, so they
     * are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BuPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BuPassThrough;
    return STATUS_SUCCESS;
}
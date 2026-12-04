/*
 * xboxgip.c — Clean-room C reimplementation of Microsoft's xboxgip.sys
 *             ("Game Input Protocol Driver", 412 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Game Input Protocol Driver"; five DLLs - ntoskrnl, HAL, ksecdd, NDIS and DevAuthE. Among the strings are "XBOXGIP" and the Network Adapter device
 *    class GUID.
 * 2. That GUID plus the NDIS import is the surprise: a game controller is enumerated as a NETWORK ADAPTER. The reason is that the Xbox wireless adapter speaks a proprietary
 *    2.4 GHz protocol, so its USB dongle really is a network device as far as Windows can tell, and NDIS is what sends and receives raw frames.
 * 3. So this driver implements the Game Input Protocol on top of NDIS. Compare xinputhid, already done: the same controller over USB or Bluetooth is a HID device, while over
 *    the wireless adapter it is a NIC. One device, two completely different classes, depending on how it is attached - the most counter-intuitive classification in this
 *    project, and the explanation for why an Xbox adapter shows up under Network Adapters.
 * 4. DevAuthE is imported here and nowhere else in this project. Wireless is a broadcast medium: any nearby adapter can hear the controller, so pairing must authenticate, and
 *    DevAuthE is the framework for device-level authentication outside the bus. A bus connection carries implied trust from the physical link; a radio carries none, which is
 *    why explicit authentication exists and why ksecdd comes along for the cryptography.
 * 5. GIP since Xbox One is Microsoft's unified game input protocol, meant to replace the Xbox 360's private XInput - self-describing device descriptors, multiple
 *    sub-devices in one controller (input plus audio plus chat), firmware update over the same protocol and bidirectional control. USB HID's shape, done wirelessly.
 * 6. Borrowing a protocol stack is rational here for three stacked reasons: the dongle genuinely presents as a USB network device, NDIS provides exactly the raw frame
 *    transport a proprietary radio protocol needs, and NDIS already handles power, selection and queueing so none of it is rewritten. The cost is classification confusion.
 *    Six drivers in this project borrow a stack now - P9Rdr over rdbss, MRxDAV over HTTP, RDPDR over rdbss, this over NDIS, fse over NDIS and WFP, bthpan over NDIS - and
 *    this one borrows furthest, from networking to game input.
 * 7. The lesson is that device classification reflects the DRIVER STACK, not the user's intuition. That the adapter appears under Network Adapters is architecturally correct
 *    and humanly baffling, which means every troubleshooting guide has to explain it - the unavoidable cost of borrowing a stack.
 * 8. All three connection paths for an Xbox controller are now covered here: wired and Bluetooth through xinputhid as HID, wireless through this driver as a NIC, with GIP
 *    unifying them above. One protocol, several transports, as SMB has with TCP, RDMA and QUIC.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The GIP frame format.
 *  - The device descriptor structure.
 *  - The authentication protocol.
 *  - The firmware update flow.
 *  - The DevAuthE interface.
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

#define XG_POOL_TAG 0x69706778u   /* 'xgpi' */
#define XG_MAX_DEVICES 4
#define XG_MAX_SUBDEVICES 4

/* Observed strings. */
static const WCHAR g_ProtocolName[] = L"XBOXGIP";
static const WCHAR g_NetClassGuid[] = L"{4d36e972-e325-11ce-bfc1-08002be10318}";   /* Network adapters */
static const WCHAR g_InterfaceGuid[] = L"{05F5CFE2-4733-4950-A6BB-07AAD01A3A84}";
static const WCHAR g_ProductInfo[] = L"Kernel-ProductInfo";
static const WCHAR g_MonthNames[] = L"JanFebMarAprMayJunJulAugSepOctNovDec";

/* What a GIP device can carry; one controller may expose several at once. */
typedef enum _XG_SUBDEVICE {
    XgSubInput = 0,                 /* buttons, sticks, triggers */
    XgSubAudio,                     /* headset */
    XgSubChat,                      /* the chat pad */
    XgSubHid                        /* a keyboard paired to the controller */
} XG_SUBDEVICE;

typedef struct _XG_DEVICE {
    ULONG       DeviceId;
    ULONG64     Address;            /* the radio address, not a USB address */
    ULONG       SubDevices;
    ULONG       ReportsSent;
    ULONG       RumbleCommands;
    ULONG       FirmwareUpdates;
    BOOLEAN     Authenticated;      /* a radio link carries no implied trust */
    BOOLEAN     Connected;
} XG_DEVICE, *PXG_DEVICE;

typedef struct _XG_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    XG_DEVICE       Devices[XG_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           FramesIn;
    ULONG           FramesOut;
    ULONG           AuthFailures;
    ULONG           ClassificationQueries;
    BOOLEAN         DevAuthAvailable;
    EX_RUNDOWN_REF  Rundown;
} XG_STATE, *PXG_STATE;

static XG_STATE g_Xg;

/* ------------------------------------------------------------------ */
/* Authentication                                                    */
/* ------------------------------------------------------------------ */

/*
 * Wireless is broadcast, so any nearby adapter could otherwise speak for the controller. Pairing authenticates over DevAuthE, and without it the device is not admitted at
 * all - there is no physical link to imply trust.
 * GAP: the DevAuthE handshake and the key exchange through kseccd.
 */
static NTSTATUS
XgAuthenticate(_Inout_ PXG_STATE State, _In_ ULONG DeviceId, _In_ BOOLEAN PairingSucceeded)
{
    ULONG i;

    if (!State->DevAuthAvailable) {
        /* No authentication framework: refuse rather than admit an unauthenticated radio peer. */
        State->AuthFailures++;
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->DeviceCount; i++) {
        PXG_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId) {
            continue;
        }
        if (!PairingSucceeded) {
            State->AuthFailures++;
            return STATUS_ACCESS_DENIED;
        }
        device->Authenticated = TRUE;
        device->Connected = TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Devices                                                           */
/* ------------------------------------------------------------------ */

/*
 * A GIP device presents sub-devices - input, audio, chat, even a keyboard - which is USB HID's model carried over a radio instead of a bus.
 */
static NTSTATUS
XgAddDevice(_Inout_ PXG_STATE State, _In_ ULONG64 Address, _In_ ULONG SubDevices,
            _Out_ PULONG DeviceId)
{
    KIRQL irql;
    PXG_DEVICE device;

    if (SubDevices == 0 || SubDevices > XG_MAX_SUBDEVICES) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= XG_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceId = State->DeviceCount;
    device->Address = Address;
    device->SubDevices = SubDevices;
    device->Authenticated = FALSE;
    device->Connected = TRUE;
    *DeviceId = device->DeviceId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ProtocolName;
    (VOID)g_NetClassGuid;           /* which is why this appears under Network Adapters */
    (VOID)g_InterfaceGuid;
    (VOID)g_ProductInfo;
    (VOID)g_MonthNames;
    return STATUS_SUCCESS;
}

/*
 * Report a frame. Note that the transport is NDIS: these bytes travel as if they were a network frame, because that is what the dongle speaks.
 */
static NTSTATUS
XgSendReport(_Inout_ PXG_STATE State, _In_ ULONG DeviceId, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->DeviceCount; i++) {
        PXG_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId) {
            continue;
        }
        if (!device->Authenticated) {
            return STATUS_ACCESS_DENIED;    /* unauthenticated radio peer */
        }
        device->ReportsSent++;
        State->FramesOut++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
XgReceiveFrame(_Inout_ PXG_STATE State, _In_ ULONG DeviceId)
{
    ULONG i;

    State->FramesIn++;

    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceId == DeviceId) {
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Bidirectional control                                             */
/* ------------------------------------------------------------------ */

/*
 * GIP is two-way: rumble and LED commands go down to the controller, and firmware can be updated over the same link. A protocol that only carried input would need a
 * second channel for those.
 */
static NTSTATUS
XgSendRumble(_Inout_ PXG_STATE State, _In_ ULONG DeviceId, _In_ ULONG Intensity)
{
    ULONG i;

    if (Intensity > 100) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->DeviceCount; i++) {
        PXG_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId) {
            continue;
        }
        if (!device->Authenticated) {
            return STATUS_ACCESS_DENIED;
        }
        device->RumbleCommands++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Firmware update over the input protocol is a deliberate risk: a failed update can brick the controller, which is why it is counted separately.
 */
static NTSTATUS
XgUpdateFirmware(_Inout_ PXG_STATE State, _In_ ULONG DeviceId, _In_ BOOLEAN Battersufficient)
{
    ULONG i;

    (VOID)Battersufficient;

    for (i = 0; i < State->DeviceCount; i++) {
        PXG_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId) {
            continue;
        }
        if (!device->Authenticated) {
            return STATUS_ACCESS_DENIED;
        }
        device->FirmwareUpdates++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Which class this device lands in is decided by the driver stack, not by what it is - hence a controller under Network Adapters.
 */
static ULONG
XgQueryClassification(_Inout_ PXG_STATE State)
{
    State->ClassificationQueries++;
    return 0x00000006;      /* IF_TYPE_ETHERNET_CSMACD, by way of the dongle */
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
XgPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG deviceId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Xg, sizeof(g_Xg));
    KeInitializeSpinLock(&g_Xg.Lock);
    ExInitializeRundownProtection(&g_Xg.Rundown);
    g_Xg.DevAuthAvailable = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Xg.Self = deviceObject;

    /* A controller pairs, sends a report, receives a frame, is told to rumble, and reports that it classifies as Ethernet. */
    (VOID)XgAddDevice(&g_Xg, 0x001122334455ULL, 3 /* input + audio + chat */, &deviceId);
    (VOID)XgAuthenticate(&g_Xg, deviceId, TRUE);
    (VOID)XgSendReport(&g_Xg, deviceId, 64);
    XgReceiveFrame(&g_Xg, deviceId);
    (VOID)XgSendRumble(&g_Xg, deviceId, 80);
    (VOID)XgUpdateFirmware(&g_Xg, deviceId, TRUE);
    (VOID)XgQueryClassification(&g_Xg);

    /* The GIP frames, the descriptors and the DevAuthE handshake are GAPs: the GIP headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = XgPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = XgPassThrough;
    return STATUS_SUCCESS;
}
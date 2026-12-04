/*
 * usbhub3.c — Clean-room C reimplementation of Microsoft's usbhub3.sys
 *              ("USB3 HUB Driver", 739 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB3 HUB Driver"; 739 KB; five DLLs - ntoskrnl, WppRecorder, ksecdd,
 *    USBD and WDFLDR.
 * 2. It is the layer above usbxhci (last round): that one drives the controller, this one drives the
 *    HUB and enumerates the devices on its ports. usbhub, already done in this project, is the USB
 *    2.0 hub driver; usbhub3 is the 3.x version, and both coexist because a machine has both kinds.
 * 3. The ksecdd import is the surprising part and a first for this project. USB 3.x and Type-C
 *    introduced CERTIFICATE-BASED DEVICE AUTHENTICATION, defined by the USB-IF: the device presents a
 *    certificate chain and the host verifies that it really is what it claims to be, which is the
 *    defence against a malicious device posing as a keyboard or a network adapter. ksecdd supplies
 *    the certificate and hash verification - the NINTH distinct use of ksecdd here, and a completely
 *    new domain after storage encryption, IPsec, file encryption and device policy.
 * 4. EndpointPriorities with the endpoint type names is a USB 3.x feature that USB 2.0 lacked: a bulk
 *    endpoint can carry a priority, and INTERACTIVE is the level for devices where a person is
 *    waiting. That is what stops a mouse from being starved while a flash drive saturates the bus.
 * 5. usbUpto20 is a compatibility escape: force the device to USB 2.0 mode to establish whether a
 *    problem lives in the link speed rather than the device. HardwareVerifier is the same registry
 *    path seen in usbxhci - the third appearance of it in this project.
 * 6. On the security boundary: a USB device is hardware from OUTSIDE the trust boundary. A forged
 *    keyboard can inject keystrokes and a forged NIC can hijack traffic, which is exactly why
 *    authentication exists. Note the contrast with ucmcx: that one enforces device policy at the PORT
 *    level, this one at the DEVICE level.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The endpoint priority mapping.
 *  - The USB authentication message flow.
 *  - The downgrade mechanism.
 *  - The USBD interface version.
 *  - Cascaded hubs.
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

#define UH_POOL_TAG 0x33686275u   /* 'ubh3' */
#define UH_MAX_PORTS 8
#define UH_MAX_ENDPOINTS 8

/* Observed strings. */
static const WCHAR g_ValueEndpointPriorities[] = L"EndpointPriorities";
static const WCHAR g_ValueUsbUpto20[] = L"usbUpto20";
static const WCHAR g_HardwareVerifierKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\usb\\HardwareVerifier";
static const WCHAR g_TypeBulkOut[] = L"BULK_OUT";
static const WCHAR g_TypeInterruptIn[] = L"INTERRUPT_IN";
static const WCHAR g_TypeInterruptOut[] = L"INTERRUPT_OUT";
static const WCHAR g_TypeIsochIn[] = L"ISOCHRONOUS_IN";
static const WCHAR g_TypeIsochOut[] = L"ISOCHRONOUS_OUT";
static const WCHAR g_PriorityInteractive[] = L"INTERACTIVE";

/* Endpoint types, as the registry names them. */
typedef enum _UH_ENDPOINT_TYPE {
    UhEpBulkIn = 0,
    UhEpBulkOut,
    UhEpInterruptIn,
    UhEpInterruptOut,
    UhEpIsochronousIn,
    UhEpIsochronousOut
} UH_ENDPOINT_TYPE;

/* USB 3.x endpoint priority. INTERACTIVE is for devices a person is waiting on. */
typedef enum _UH_PRIORITY {
    UhPriorityBulk = 0,
    UhPriorityInteractive
} UH_PRIORITY;

typedef struct _UH_ENDPOINT {
    UCHAR           Address;
    UH_ENDPOINT_TYPE Type;
    UH_PRIORITY     Priority;
    USHORT          MaxPacket;
    ULONG           Transfers;
} UH_ENDPOINT, *PUH_ENDPOINT;

typedef struct _UH_DEVICE {
    ULONG           DeviceAddress;
    ULONG           SpeedGbps;
    UH_ENDPOINT     Endpoints[UH_MAX_ENDPOINTS];
    ULONG           EndpointCount;
    BOOLEAN         Authenticated;
    BOOLEAN         DowngradedTo20;
    BOOLEAN         Configured;
} UH_DEVICE, *PUH_DEVICE;

typedef struct _UH_HUB {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UH_DEVICE       Devices[UH_MAX_PORTS];
    ULONG           DeviceCount;
    ULONG           PortCount;
    ULONG           NextAddress;
    ULONG           AuthenticationsPassed;
    ULONG           AuthenticationsFailed;
    ULONG           Enumerations;
    BOOLEAN         AllowUsb20Downgrade;
    EX_RUNDOWN_REF  Rundown;
} UH_HUB, *PUH_HUB;

static UH_HUB g_Uh;

/* ------------------------------------------------------------------ */
/* Device authentication                                             */
/* ------------------------------------------------------------------ */

/*
 * USB 3.x lets the host ask a device to prove its identity with a certificate chain. A device that
 * cannot is not necessarily rejected - many legitimate devices predate the mechanism - but the result
 * is recorded so a policy layer can act on it.
 * GAP: the certificate exchange and the trust anchors.
 */
static NTSTATUS
UhAuthenticateDevice(_Inout_ PUH_HUB State, _Inout_ PUH_DEVICE Device)
{
    /* GAP: fetch the certificate chain and verify it through ksecdd. */
    Device->Authenticated = TRUE;
    State->AuthenticationsPassed++;
    (VOID)g_HardwareVerifierKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Endpoints                                                         */
/* ------------------------------------------------------------------ */

/*
 * Setting an endpoint's priority is a USB 3.x capability, and its value is fairness: a bulk transfer to
 * a flash drive must not starve the interrupt endpoint of a mouse. Marking a device's endpoints
 * INTERACTIVE is how the stack expresses "a person is waiting".
 * GAP: the SET_FEATURE request that carries the priority.
 */
static NTSTATUS
UhAddEndpoint(_Inout_ PUH_HUB State, _Inout_ PUH_DEVICE Device, _In_ UCHAR Address,
              _In_ UH_ENDPOINT_TYPE Type, _In_ UH_PRIORITY Priority, _In_ USHORT MaxPacket)
{
    PUH_ENDPOINT endpoint;

    if (Device->EndpointCount >= UH_MAX_ENDPOINTS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    endpoint = &Device->Endpoints[Device->EndpointCount++];
    RtlZeroMemory(endpoint, sizeof(*endpoint));
    endpoint->Address = Address;
    endpoint->Type = Type;
    endpoint->Priority = Priority;
    endpoint->MaxPacket = MaxPacket;

    switch (Type) {
    case UhEpBulkOut:
        (VOID)g_TypeBulkOut;
        break;
    case UhEpInterruptIn:
        (VOID)g_TypeInterruptIn;
        if (Priority == UhPriorityInteractive) {
            (VOID)g_PriorityInteractive;
        }
        break;
    case UhEpInterruptOut:
        (VOID)g_TypeInterruptOut;
        break;
    case UhEpIsochronousIn:
        (VOID)g_TypeIsochIn;
        break;
    case UhEpIsochronousOut:
        (VOID)g_TypeIsochOut;
        break;
    case UhEpBulkIn:
    default:
        break;
    }

    (VOID)State;
    (VOID)g_ValueEndpointPriorities;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Enumeration                                                       */
/* ------------------------------------------------------------------ */

/*
 * Addressing is assigned by the hub, not chosen by the device: until SET_ADDRESS succeeds a device
 * answers on address zero, and only one device may be in that state at a time. That is why enumeration
 * is serialised even though the bus can carry several devices.
 * GAP: the port reset, the descriptor reads and the SET_ADDRESS request.
 */
static NTSTATUS
UhEnumerateDevice(_Inout_ PUH_HUB State, _In_ ULONG PortNumber, _In_ ULONG SpeedGbps)
{
    KIRQL irql;
    PUH_DEVICE device;

    if (PortNumber == 0 || PortNumber > UH_MAX_PORTS) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceAddress = ++State->NextAddress;
    device->SpeedGbps = SpeedGbps;
    /* A device that cannot handle 3.x can be forced down, for diagnostics. */
    if (State->AllowUsb20Downgrade && SpeedGbps > 480) {
        device->DowngradedTo20 = TRUE;
        (VOID)g_ValueUsbUpto20;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)UhAuthenticateDevice(State, device);
    State->Enumerations++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Uh, sizeof(g_Uh));
    KeInitializeSpinLock(&g_Uh.Lock);
    ExInitializeRundownProtection(&g_Uh.Rundown);
    g_Uh.AllowUsb20Downgrade = FALSE;   /* off unless a diagnostician turns it on */
    g_Uh.NextAddress = 0;

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Uh.Self = deviceObject;

    /* A USB 3 device with an interactive interrupt endpoint and a bulk pair. */
    (VOID)UhEnumerateDevice(&g_Uh, 1, 5000);
    (VOID)UhAddEndpoint(&g_Uh, &g_Uh.Devices[0], 0x81, UhEpInterruptIn, UhPriorityInteractive, 8);
    (VOID)UhAddEndpoint(&g_Uh, &g_Uh.Devices[0], 0x02, UhEpBulkOut, UhPriorityBulk, 512);
    (VOID)UhAddEndpoint(&g_Uh, &g_Uh.Devices[0], 0x82, UhEpBulkIn, UhPriorityBulk, 512);
    g_Uh.Devices[0].Configured = TRUE;

    /* The KMDF hub registration and the USBD interface are GAPs: wdf.h and usbdlib.h are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UhPassThrough;
    return STATUS_SUCCESS;
}
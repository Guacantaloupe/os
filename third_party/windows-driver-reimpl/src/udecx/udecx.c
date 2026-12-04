/*
 * udecx.c — Clean-room C reimplementation of Microsoft's UdeCx.sys
 *            (FileDescription "\"udecx.DRIVER\"", 88 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is the literal unexpanded string "udecx.DRIVER", quotes included -
 *    a placeholder nobody bothered to fill in. Three DLLs: ntoskrnl, WDFLDR and WppRecorder.
 * 2. UdeCx is the mirror image of ufx01000 (round 216). That one lets REAL controller hardware act as
 *    a USB device; this one lets SOFTWARE pretend to be a USB device on a virtual host controller it
 *    also creates. The purpose is testing: you can develop a USB device driver with no hardware at
 *    all.
 * 3. IsUsb30PortRemovable is the string that shows the abstraction: the virtual controller has PORTS,
 *    they can be USB 3.0, and removability is a property. That last part matters for testing because a
 *    device driver may take a different path for a removable device than for a fixed one - the same
 *    distinction sdstor's NonremovableDevice and ramdisk's MarkRamdisksAsRemovable make.
 * 4. This is another instance of the "pretend there is hardware" family in this project, alongside
 *    swenum (a fake bus), tsusbhub (a fake hub) and basicrender (a fake display adapter). Here what is
 *    faked is a complete USB device.
 * 5. The value judgement worth recording: device emulation multiplies driver development. Tests can
 *    run in CI with no hardware, failures are easy to inject (unplug, timeout, corrupt packet) in ways
 *    real hardware will not cooperate with, and several virtual devices can run at once. The limit is
 *    that UdeCx emulates only down to the host-controller interface - it cannot reproduce real timing
 *    or electrical behaviour, so passing against the emulator is not passing against hardware.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The virtual controller's register model.
 *  - The endpoint callback interface.
 *  - How descriptors are reported.
 *  - Error injection capability.
 *  - Registration with the USB stack.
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

#define UX_POOL_TAG 0x78636564u   /* 'decx' */
#define UX_MAX_PORTS 4
#define UX_MAX_ENDPOINTS 8

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\Udecx";
static const WCHAR g_ValuePortRemovable[] = L"IsUsb30PortRemovable";

/* The virtual controller's port: USB 2 or 3, and removable or not. */
typedef struct _UX_PORT {
    ULONG   PortNumber;
    BOOLEAN IsUsb30;
    BOOLEAN Removable;
    BOOLEAN DeviceAttached;
} UX_PORT, *PUX_PORT;

/* An endpoint of the emulated device: the driver behind it answers the transfers. */
typedef struct _UX_ENDPOINT {
    UCHAR   Address;
    UCHAR   Type;
    USHORT  MaxPacket;
    ULONG   PendingTransfers;
    BOOLEAN Enabled;
} UX_ENDPOINT, *PUX_ENDPOINT;

typedef struct _UX_DEVICE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UX_PORT         Ports[UX_MAX_PORTS];
    ULONG           PortCount;
    UX_ENDPOINT     Endpoints[UX_MAX_ENDPOINTS];
    ULONG           EndpointCount;
    UCHAR           DeviceDescriptor[18];
    ULONG           Configurations;
    ULONG           TransfersRouted;
    ULONG           StalledEndpoints;
    BOOLEAN         ControllerRegistered;
    EX_RUNDOWN_REF  Rundown;
} UX_DEVICE, *PUX_DEVICE;

static UX_DEVICE g_Ux;

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

/*
 * Removability is a property the virtual controller must be able to set, because a device driver under
 * test can behave differently for a fixed device than for a removable one.
 */
static NTSTATUS
UxAddPort(_Inout_ PUX_DEVICE State, _In_ ULONG PortNumber, _In_ BOOLEAN IsUsb30,
          _In_ BOOLEAN Removable)
{
    KIRQL irql;
    PUX_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= UX_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortNumber = PortNumber;
    port->IsUsb30 = IsUsb30;
    port->Removable = Removable;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValuePortRemovable;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Endpoints                                                         */
/* ------------------------------------------------------------------ */

/*
 * The emulated device's endpoints are answered by the client driver's callbacks: UdeCx routes the
 * transfer and the client decides what the device "does". That indirection is what makes error
 * injection possible - the client can return a stall on demand.
 * GAP: the callback interface and the transfer context.
 */
static NTSTATUS
UxAddEndpoint(_Inout_ PUX_DEVICE State, _In_ UCHAR Address, _In_ UCHAR Type, _In_ USHORT MaxPacket)
{
    KIRQL irql;
    PUX_ENDPOINT endpoint;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EndpointCount >= UX_MAX_ENDPOINTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    endpoint = &State->Endpoints[State->EndpointCount++];
    RtlZeroMemory(endpoint, sizeof(*endpoint));
    endpoint->Address = Address;
    endpoint->Type = Type;
    endpoint->MaxPacket = MaxPacket;
    endpoint->Enabled = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Transfer routing                                                  */
/* ------------------------------------------------------------------ */

/*
 * A transfer to the emulated device goes to the client's callback for that endpoint. A stalled endpoint
 * answers with a STALL, which is exactly how a real device reports "I do not support this" - so the
 * upper stack sees the same thing it would on hardware.
 * GAP: the actual callback invocation and the URB completion.
 */
static NTSTATUS
UxRouteTransfer(_Inout_ PUX_DEVICE State, _In_ UCHAR EndpointAddress, _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->EndpointCount; i++) {
        PUX_ENDPOINT endpoint = &State->Endpoints[i];

        if (endpoint->Address != EndpointAddress) {
            continue;
        }
        if (!endpoint->Enabled) {
            State->StalledEndpoints++;
            return STATUS_UNSUCCESSFUL;     /* a STALL, as a real device would report */
        }
        endpoint->PendingTransfers++;
        State->TransfersRouted++;
        (VOID)Length;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;        /* no such endpoint: the host would stall too */
}

/* ------------------------------------------------------------------ */
/* Descriptors                                                       */
/* ------------------------------------------------------------------ */

/*
 * The emulated device supplies its own descriptors; the framework only passes them up. That is why a
 * client can emulate a keyboard, a storage device or anything else without this driver knowing.
 */
static NTSTATUS
UxSetDeviceDescriptor(_Inout_ PUX_DEVICE State, _In_reads_(Length) const UCHAR *Descriptor,
                      _In_ ULONG Length)
{
    if (Descriptor == NULL || Length < 18) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlCopyMemory(State->DeviceDescriptor, Descriptor, 18);    /* the part the host asks for first */
    (VOID)g_DeviceName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR descriptor[18];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ux, sizeof(g_Ux));
    KeInitializeSpinLock(&g_Ux.Lock);
    ExInitializeRundownProtection(&g_Ux.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ux.Self = deviceObject;

    /* A removable USB 3 port with a device presenting a control and a bulk endpoint. */
    (VOID)UxAddPort(&g_Ux, 1, TRUE, TRUE);
    (VOID)UxAddEndpoint(&g_Ux, 0x00, 0, 64);
    (VOID)UxAddEndpoint(&g_Ux, 0x81, 2, 512);

    RtlZeroMemory(descriptor, sizeof(descriptor));
    descriptor[0] = 18;
    descriptor[1] = 1;                  /* DEVICE descriptor */
    (VOID)UxSetDeviceDescriptor(&g_Ux, descriptor, sizeof(descriptor));
    (VOID)UxRouteTransfer(&g_Ux, 0x81, 512);
    g_Ux.ControllerRegistered = TRUE;   /* GAP: the registration with the USB stack */

    /* The KMDF registration and the USB stack interface are GAPs: wdf.h and udecx.h are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UxPassThrough;
    return STATUS_SUCCESS;
}
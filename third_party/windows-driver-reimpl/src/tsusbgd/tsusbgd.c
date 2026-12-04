/*
 * tsusbgd.c — Clean-room C reimplementation of Microsoft's tsusbgd.sys
 *              ("Remote Desktop Generic USB Driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Remote Desktop Generic USB Driver"; two DLLs - ntoskrnl and
 *    WDFLDR (KMDF). The string table holds NOTHING but the version resource.
 * 2. RDP does not forward USB devices by default: a flash drive or a smart card plugged
 *    into the client is invisible to the session. tsusbgd is the session-side half of
 *    generic USB redirection - it creates a VIRTUAL USB device so the remote system
 *    believes the local device is plugged into it. The client half is TsUsbHub plus the
 *    user-mode component that ships the requests out.
 * 3. "Generic" is the important word: this is not tailored to one device class the way a
 *    smart-card redirector would be. It must reproduce full USB device semantics -
 *    enumeration, configuration, interfaces, endpoints, control and bulk transfers - for
 *    ANY device.
 * 4. That is also why the string table is empty. Descriptors, capabilities and endpoint
 *    layouts all come from the real device at the far end, so this driver is a forwarding
 *    endpoint with no policy, no device name and no configuration of its own. A proxy
 *    driver whose behaviour is entirely determined by its peer needs no local parameters.
 * 5. Consider the USB drivers already done here: usbhub enumerates a real hub, usbccgp
 *    splits a composite device, usbccid speaks CCID to a reader - and tsusbgd impersonates
 *    whatever is at the other end of the RDP channel.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The RDP USB channel protocol.
 *  - How isochronous transfers are handled - supported or refused.
 *  - Descriptor caching policy.
 *  - Bandwidth and latency adaptation.
 *  - The handshake with TsUsbHub.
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
#ifndef STATUS_DEVICE_NOT_CONNECTED
#define STATUS_DEVICE_NOT_CONNECTED ((NTSTATUS)0xC000009FL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
#ifndef FILE_DEVICE_USB
#define FILE_DEVICE_USB 0x00000022u
#endif

#define TG_POOL_TAG 0x67757374u   /* 'tsug' */
#define TG_MAX_ENDPOINTS 8
#define TG_MAX_DESCRIPTOR 256

/* USB transfer types, only some of which survive an RDP round trip well. */
typedef enum _TG_TRANSFER {
    TgTransferControl = 0,
    TgTransferBulk,
    TgTransferInterrupt,
    TgTransferIsochronous       /* audio and video: the hard case */
} TG_TRANSFER;

typedef struct _TG_ENDPOINT {
    UCHAR           Address;
    TG_TRANSFER     Type;
    USHORT          MaxPacketSize;
    ULONG           Transfers;
} TG_ENDPOINT, *PTG_ENDPOINT;

typedef struct _TG_VIRTUAL_DEVICE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UCHAR           DeviceDescriptor[TG_MAX_DESCRIPTOR];
    ULONG           DescriptorLength;
    TG_ENDPOINT     Endpoints[TG_MAX_ENDPOINTS];
    ULONG           EndpointCount;
    ULONG           ControlTransfers;
    ULONG           RefusedIsochronous;
    ULONG           DroppedTransfers;
    BOOLEAN         Configured;
    BOOLEAN         Attached;
    EX_RUNDOWN_REF  Rundown;
} TG_VIRTUAL_DEVICE, *PTG_VIRTUAL_DEVICE;

static TG_VIRTUAL_DEVICE g_Tg;

/* ------------------------------------------------------------------ */
/* Descriptor relay                                                  */
/* ------------------------------------------------------------------ */

/*
 * The descriptor is the local device's, not ours. Caching it is a latency optimisation -
 * a GET_DESCRIPTOR round trip over RDP costs milliseconds, and enumeration asks for the
 * descriptor repeatedly.
 * GAP: the RDP channel request that fetches it, and when the cache is invalidated.
 */
static NTSTATUS
TgCacheDescriptor(_Inout_ PTG_VIRTUAL_DEVICE State, _In_reads_(Length) const UCHAR *Descriptor,
                  _In_ ULONG Length)
{
    if (Descriptor == NULL || Length == 0 || Length > TG_MAX_DESCRIPTOR) {
        return STATUS_UNSUCCESSFUL;
    }

    RtlCopyMemory(State->DeviceDescriptor, Descriptor, Length);
    State->DescriptorLength = Length;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Endpoint setup                                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS
TgAddEndpoint(_Inout_ PTG_VIRTUAL_DEVICE State, _In_ UCHAR Address, _In_ TG_TRANSFER Type,
              _In_ USHORT MaxPacketSize)
{
    KIRQL irql;
    PTG_ENDPOINT endpoint;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EndpointCount >= TG_MAX_ENDPOINTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    endpoint = &State->Endpoints[State->EndpointCount++];
    RtlZeroMemory(endpoint, sizeof(*endpoint));
    endpoint->Address = Address;
    endpoint->Type = Type;
    endpoint->MaxPacketSize = MaxPacketSize;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Transfer forwarding                                               */
/* ------------------------------------------------------------------ */

/*
 * Isochronous transfers are refused rather than attempted. They require bounded latency
 * and no retransmission, which an RDP link cannot promise - a half-working audio endpoint
 * is worse than an honest refusal, because the upper layers will keep retrying something
 * that can never work.
 * GAP: whether the original refuses them or degrades them.
 */
static NTSTATUS
TgSubmitTransfer(_Inout_ PTG_VIRTUAL_DEVICE State, _In_ UCHAR EndpointAddress,
                 _In_ ULONG Length)
{
    ULONG i;

    if (!State->Attached || !State->Configured) {
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    for (i = 0; i < State->EndpointCount; i++) {
        PTG_ENDPOINT endpoint = &State->Endpoints[i];

        if (endpoint->Address != EndpointAddress) {
            continue;
        }
        if (endpoint->Type == TgTransferIsochronous) {
            State->RefusedIsochronous++;
            return STATUS_NOT_SUPPORTED;
        }
        /* GAP: ship the transfer over the RDP channel and wait for the completion. */
        endpoint->Transfers++;
        if (endpoint->Type == TgTransferControl) {
            State->ControlTransfers++;
        }
        (VOID)Length;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Attachment                                                        */
/* ------------------------------------------------------------------ */

/*
 * Removal is not an error: the client may unplug the device, or the session may lose its
 * transport. Either way the virtual device goes away and the remote PnP stack must be told.
 */
static VOID
TgDetach(_Inout_ PTG_VIRTUAL_DEVICE State)
{
    State->Attached = FALSE;
    State->Configured = FALSE;
    /* GAP: report device removal upward so the remote stack tears down its child. */
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TgPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Tg, sizeof(g_Tg));
    KeInitializeSpinLock(&g_Tg.Lock);
    ExInitializeRundownProtection(&g_Tg.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_USB,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Tg.Self = deviceObject;
    g_Tg.Attached = TRUE;
    g_Tg.Configured = TRUE;

    /* An 18-byte device descriptor, as every USB device starts with. */
    RtlZeroMemory(descriptor, sizeof(descriptor));
    descriptor[0] = 18;                 /* bLength */
    descriptor[1] = 1;                  /* bDescriptorType = DEVICE */
    (VOID)TgCacheDescriptor(&g_Tg, descriptor, sizeof(descriptor));

    (VOID)TgAddEndpoint(&g_Tg, 0x00, TgTransferControl, 64);
    (VOID)TgAddEndpoint(&g_Tg, 0x81, TgTransferBulk, 512);
    (VOID)TgAddEndpoint(&g_Tg, 0x82, TgTransferIsochronous, 192);

    (VOID)TgSubmitTransfer(&g_Tg, 0x00, 18);    /* control: fine */
    (VOID)TgSubmitTransfer(&g_Tg, 0x81, 512);   /* bulk: fine */
    (VOID)TgSubmitTransfer(&g_Tg, 0x82, 192);   /* isochronous: refused */

    TgDetach(&g_Tg);

    /* KMDF registration is a GAP: wdf.h is not in this header set, so the device and
     * PDO creation are recorded rather than approximated. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TgPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TgPassThrough;
    return STATUS_SUCCESS;
}
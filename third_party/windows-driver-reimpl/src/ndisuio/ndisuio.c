/*
 * ndisuio.c — Clean-room C reimplementation of Microsoft's ndisuio.sys
 *              ("NDIS User mode I/O driver", 100 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NDIS User mode I/O driver"; two DLLs - ntoskrnl and NDIS. Strings: \Device\Ndisuio
 *    and \Device\WwanProt.
 * 2. NDIS has two data paths: a protocol driver such as tcpip consumes frames IN THE KERNEL, while this driver
 *    hands raw ethernet frames to USER MODE and takes frames from it, bypassing TCP/IP altogether. Bridges,
 *    promiscuous-mode tools and custom layer-2 protocols need exactly that.
 * 3. \Device\WwanProt explains the second device: Wireless WAN. The cellular stack needs a user-mode protocol
 *    layer for AT commands, MBIM and QMI because those control protocols vary per module vendor and change too
 *    often to live in the kernel. So this one driver offers two channels, a generic frame path and a WWAN one.
 * 4. The capability is dangerous and its ACL has to reflect that: a user-mode program with direct frame access
 *    can forge any source MAC, observe every frame on the adapter in promiscuous mode, and bypass WFP rules
 *    that sit in the kernel protocol stack. This puts it in the same class as vhf (which can inject
 *    keystrokes), ksld (which can read any process) and wudfpf (user-mode device stacks) - all gated by driver
 *    signature and device ACL, never by obscurity.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The device ACL, which the string table does not show.
 *  - Frame queue size and drop policy.
 *  - Whether WFP sees these frames at all.
 *  - The WwanProt message format.
 *  - Promiscuous mode.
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

#define NU_POOL_TAG 0x75646e75u   /* 'undu' */
#define NU_QUEUE_DEPTH 16
#define NU_MAX_FRAME 2048

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\Ndisuio";
static const WCHAR g_DosName[] = L"\\DosDevices\\Ndisuio";
static const WCHAR g_WwanProtName[] = L"\\Device\\WwanProt";

/* One received frame waiting for user mode. */
typedef struct _NU_FRAME {
    ULONG   Length;
    UCHAR   Data[NU_MAX_FRAME];
    BOOLEAN Valid;
} NU_FRAME, *PNU_FRAME;

/* One adapter opened from user mode. */
typedef struct _NU_BINDING {
    ULONG       BindingId;
    ULONG       AdapterIndex;
    ULONG64     FramesSent;
    ULONG64     FramesReceived;
    BOOLEAN     Promiscuous;
    BOOLEAN     Open;
} NU_BINDING, *PNU_BINDING;

typedef struct _NU_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NU_BINDING      Bindings[4];
    ULONG           BindingCount;
    NU_FRAME        Queue[NU_QUEUE_DEPTH];
    ULONG           QueueHead;
    ULONG           QueueTail;
    ULONG64         DroppedFrames;
    ULONG           WwanSessions;
    BOOLEAN         ProtocolRegistered;
    EX_RUNDOWN_REF  Rundown;
} NU_STATE, *PNU_STATE;

static NU_STATE g_Nu;

/* ------------------------------------------------------------------ */
/* Bindings                                                          */
/* ------------------------------------------------------------------ */

/*
 * One binding per open adapter. The frame path and the protocol stack can both be bound to the same adapter at
 * the same time, which is why this is a binding and not ownership.
 * GAP: the NDIS protocol registration and the binding calls.
 */
static NTSTATUS
NuOpenBinding(_Inout_ PNU_STATE State, _In_ ULONG AdapterIndex, _In_ BOOLEAN Promiscuous,
              _Out_ PULONG BindingId)
{
    KIRQL irql;
    PNU_BINDING binding;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->BindingCount >= 4) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    binding = &State->Bindings[State->BindingCount++];
    RtlZeroMemory(binding, sizeof(*binding));
    binding->BindingId = State->BindingCount;
    binding->AdapterIndex = AdapterIndex;
    binding->Promiscuous = Promiscuous;
    binding->Open = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *BindingId = binding->BindingId;
    (VOID)g_DeviceName;
    (VOID)g_DosName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Receive queue                                                     */
/* ------------------------------------------------------------------ */

/*
 * The queue is bounded because user mode may stop reading at any moment, and an unbounded kernel queue would
 * simply consume all memory. Dropping is the correct response, and the drop is counted so the user-mode side
 * can tell its capture is incomplete.
 * GAP: the actual NDIS indication callback.
 */
static NTSTATUS
NuIndicateFrame(_Inout_ PNU_STATE State, _In_reads_(Length) const UCHAR *Frame, _In_ ULONG Length)
{
    PNU_FRAME slot;
    KIRQL irql;

    if (Frame == NULL || Length == 0 || Length > NU_MAX_FRAME) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    slot = &State->Queue[State->QueueTail];
    if (slot->Valid) {
        State->DroppedFrames++;
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;   /* queue full: drop and count */
    }
    slot->Length = Length;
    RtlCopyMemory(slot->Data, Frame, Length);
    slot->Valid = TRUE;
    State->QueueTail = (State->QueueTail + 1) % NU_QUEUE_DEPTH;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

static NTSTATUS
NuReadFrame(_Inout_ PNU_STATE State, _Out_writes_(Capacity) UCHAR *Buffer, _In_ ULONG Capacity,
            _Out_ PULONG Length)
{
    PNU_FRAME slot;
    KIRQL irql;

    if (Buffer == NULL || Capacity == 0 || Length == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    slot = &State->Queue[State->QueueHead];
    if (!slot->Valid) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_UNSUCCESSFUL;             /* nothing queued */
    }
    if (slot->Length > Capacity) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;   /* never truncate a frame: partial frames mislead */
    }
    RtlCopyMemory(Buffer, slot->Data, slot->Length);
    *Length = slot->Length;
    slot->Valid = FALSE;
    State->QueueHead = (State->QueueHead + 1) % NU_QUEUE_DEPTH;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Send                                                              */
/* ------------------------------------------------------------------ */

/*
 * A frame from user mode goes out through NDIS. Note that no validation of the source MAC happens here - that
 * is precisely the capability this driver grants, and why its device ACL is the only gate.
 */
static NTSTATUS
NuSendFrame(_Inout_ PNU_STATE State, _In_ ULONG BindingId,
            _In_reads_(Length) const UCHAR *Frame, _In_ ULONG Length)
{
    ULONG i;

    if (Frame == NULL || Length == 0 || Length > NU_MAX_FRAME) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->BindingCount; i++) {
        if (State->Bindings[i].BindingId != BindingId || !State->Bindings[i].Open) {
            continue;
        }
        /* GAP: NdisSendNetBufferLists on the bound adapter. */
        State->Bindings[i].FramesSent++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* WWAN                                                              */
/* ------------------------------------------------------------------ */

/*
 * The WWAN channel exists separately because cellular control protocols - AT, MBIM, QMI - differ per module
 * vendor and change too often for the kernel. That is a judgement about rate of change, not about complexity.
 */
static NTSTATUS
NuWwanAttach(_Inout_ PNU_STATE State)
{
    State->WwanSessions++;
    (VOID)g_WwanProtName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NuCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the administrative-only check that guards this device. */
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
NuPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING dos;
    UNICODE_STRING wwan;
    ULONG bindingId = 0;
    UCHAR frame[64];
    ULONG readLength = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nu, sizeof(g_Nu));
    KeInitializeSpinLock(&g_Nu.Lock);
    ExInitializeRundownProtection(&g_Nu.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);
    RtlInitUnicodeString(&wwan, (PWSTR)g_WwanProtName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nu.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    /* A promiscuous binding, one received frame read back, and a WWAN session. */
    (VOID)NuOpenBinding(&g_Nu, 0, TRUE, &bindingId);
    RtlZeroMemory(frame, sizeof(frame));
    (VOID)NuIndicateFrame(&g_Nu, frame, sizeof(frame));
    (VOID)NuReadFrame(&g_Nu, frame, sizeof(frame), &readLength);
    (VOID)NuSendFrame(&g_Nu, bindingId, frame, sizeof(frame));
    (VOID)NuWwanAttach(&g_Nu);
    g_Nu.ProtocolRegistered = TRUE;     /* GAP: NdisRegisterProtocolDriver */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NuCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NuPassThrough;
    return STATUS_SUCCESS;
}
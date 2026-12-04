/*
 * wudfrd.c — Clean-room C reimplementation of Microsoft's WUDFRd.sys
 *             ("Windows Driver Foundation - User-mode Driver Framework Reflector", 411 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription truncated; four DLLs - ntoskrnl, WMILIB, WppRecorder and WDFLDR. Strings include four LPC port names and, unusually, two SOURCE PATHS from
 *    Microsoft's own tree.
 * 2. Those paths are the most direct structural evidence in this project:
 *    minkernel\wdf\framework\umdf\common\lpc\wdflpc.hpp and ...\clientserver\object.hpp. They came from __FILE__ inside assertion macros, and they say a great deal -
 *    "minkernel" is the shared kernel repository, umdf is the framework, lpc is local procedure communication and clientserver is the object model. So UMDF is a
 *    client/server architecture over LPC, stated by a file name rather than inferred from behaviour.
 * 3. The reflector is UMDF's kernel half: a user-mode driver cannot receive an IRP, so this receives it, reflects it over LPC to WUDFHost.exe, and reflects the answer
 *    back. wudfpf, already done, enumerates UMDF devices; an instance of this reflects I/O for each one.
 * 4. Four ports rather than one, because the timing requirements differ. IoCancelPort is separate so a cancellation can jump the queue - a stuck I/O must remain
 *    cancellable, the same reasoning as Storport's cancel-safe queue. IoEventPort carries ordinary I/O, SystemEventPort carries power and system events, and
 *    NonStateChangingEventPort carries reads that alter nothing and may therefore run alongside state changes. Classifying channels by semantics, as FltMgr does with
 *    altitude bands.
 * 5. LifetimeID and TargetDeviceRegistration are the indirectness of user mode made concrete: a UMDF driver cannot touch hardware, so it registers against a kernel
 *    device and lets the reflector route to it, and a lifetime id exists so leaked instances can be detected.
 * 6. RdPnpTrackerWithIrp and RdCancelWorkItem name the reflector's two hard problems - tracking PnP state when a device may vanish at any moment, and cancelling
 *    asynchronous work that may already be in flight. State synchronisation across the kernel/user boundary, as AppvStrm's cancelled stream faults show from the other
 *    side.
 * 7. The trade UMDF makes is worth quantifying: two LPC transitions per I/O, a restricted API, and no hardware access - in exchange for a driver crash that kills a
 *    process instead of the machine. Fine for a printer or a scanner whose protocol is complicated and whose hardware is not; useless for anything needing interrupts
 *    or DMA. This driver is the shared kernel proxy for every UMDF device in the system.
 * 8. Methodologically these two source paths show how far black-box analysis can reach. No source was read, yet the names say which repository, which subsystem and
 *    which abstraction. Metadata leaking architecture is now five kinds here: internal function names in ntfs, source paths here, internal image names in l1vhlwf,
 *    development codenames in mrxsmb20 and build stamps in nvstor - which is the other side of this project's interest in public PDB symbols: even without them, the
 *    binaries talk.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The LPC message format.
 *  - Port dispatch logic.
 *  - The PnP state machine.
 *  - The WUDFHost protocol.
 *  - Work item lifetimes.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_CANCELLED
#define STATUS_CANCELLED ((NTSTATUS)0xC0000120L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define WR_POOL_TAG 0x64727777u   /* 'wwrd' */
#define WR_MAX_DEVICES 4
#define WR_MAX_WORKITEMS 8

/* Observed strings: four ports because the timing requirements differ. */
static const WCHAR g_CancelPort[] = L"IoCancelPortName";
static const WCHAR g_IoPort[] = L"IoEventPortName";
static const WCHAR g_NonStatePort[] = L"NonStateChangingEventPortName";
static const WCHAR g_SystemPort[] = L"SystemEventPortName";
static const WCHAR g_ValueLifetimeId[] = L"LifetimeID";
static const WCHAR g_CreateContext[] = L"CreateContext";
static const WCHAR g_FdoContextStorage[] = L"WudfFdoCreateContextStorage";
static const WCHAR g_PnpTracker[] = L"RdPnpTrackerWithIrp";
static const WCHAR g_TargetRegistration[] = L"TargetDeviceRegistration";
static const WCHAR g_CancelWorkItem[] = L"RdCancelWorkItem";
/* Source paths leaked by __FILE__ in assertion macros. */
static const WCHAR g_SourceLpc[] = L"minkernel\\wdf\\framework\\umdf\\common\\lpc\\wdflpc.hpp";
static const WCHAR g_SourceObject[] = L"minkernel\\wdf\\framework\\umdf\\common\\inc\\clientserver\\object.hpp";

/* Which of the four channels an event belongs on. */
typedef enum _WR_CHANNEL {
    WrChannelCancel = 0,            /* must jump the queue */
    WrChannelIo,                    /* ordinary, may queue */
    WrChannelNonStateChanging,      /* read-only: may run alongside state changes */
    WrChannelSystem                 /* power and system events */
} WR_CHANNEL;

/* A work item in flight to user mode. */
typedef struct _WR_WORKITEM {
    ULONG       WorkItemId;
    ULONG       DeviceId;
    WR_CHANNEL  Channel;
    ULONG64     LifetimeId;         /* detects a leaked instance */
    BOOLEAN     Cancelled;
    BOOLEAN     Completed;
    BOOLEAN     Active;
} WR_WORKITEM, *PWR_WORKITEM;

typedef struct _WR_DEVICE {
    ULONG       DeviceId;
    ULONG64     LifetimeId;
    ULONG       ReflectedIos;
    ULONG       CancelsReflected;
    ULONG       StateChanges;
    BOOLEAN     PnpPresent;         /* a device may vanish at any moment */
    BOOLEAN     TargetRegistered;
} WR_DEVICE, *PWR_DEVICE;

typedef struct _WR_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WR_DEVICE       Devices[WR_MAX_DEVICES];
    ULONG           DeviceCount;
    WR_WORKITEM     WorkItems[WR_MAX_WORKITEMS];
    ULONG           WorkItemCount;
    ULONG           LpcTransitions; /* two per I/O: kernel to user and back */
    ULONG           CancelsBypassedQueue;
    ULONG           PnpRemovals;
    ULONG           LeakedLifetimes;
    EX_RUNDOWN_REF  Rundown;
} WR_STATE, *PWR_STATE;

static WR_STATE g_Wr;

/* ------------------------------------------------------------------ */
/* Channels                                                          */
/* ------------------------------------------------------------------ */

/*
 * Cancellation gets its own channel because it must be able to overtake everything else - a stuck I/O that has to wait behind the queue it is stuck in can never be
 * cancelled. Reads that change nothing get a third channel so they may run alongside state changes without being serialised behind them.
 */
static NTSTATUS
WrReflect(_Inout_ PWR_STATE State, _In_ ULONG DeviceId, _In_ WR_CHANNEL Channel)
{
    ULONG i;

    if (Channel > WrChannelSystem) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->DeviceCount; i++) {
        PWR_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId) {
            continue;
        }
        if (!device->PnpPresent) {
            /* The device is gone: an in-flight request has nowhere to go. */
            State->PnpRemovals++;
            return STATUS_UNSUCCESSFUL;
        }

        /* Two LPC transitions per reflected I/O, and that is the cost of user mode. */
        State->LpcTransitions += 2;
        device->ReflectedIos++;

        if (Channel == WrChannelCancel) {
            /* The bypass: it does not queue behind the I/O it is cancelling. */
            State->CancelsBypassedQueue++;
            device->CancelsReflected++;
        }
        if (Channel == WrChannelIo || Channel == WrChannelSystem) {
            device->StateChanges++;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Work items                                                        */
/* ------------------------------------------------------------------ */

static NTSTATUS
WrQueueWorkItem(_Inout_ PWR_STATE State, _In_ ULONG DeviceId, _In_ WR_CHANNEL Channel,
                _Out_ PULONG WorkItemId)
{
    KIRQL irql;
    PWR_WORKITEM item;
    ULONG i;
    ULONG64 lifetime = 0;

    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceId == DeviceId) {
            lifetime = State->Devices[i].LifetimeId;
            break;
        }
    }
    if (lifetime == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->WorkItemCount >= WR_MAX_WORKITEMS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    item = &State->WorkItems[State->WorkItemCount++];
    RtlZeroMemory(item, sizeof(*item));
    item->WorkItemId = State->WorkItemCount;
    item->DeviceId = DeviceId;
    item->Channel = Channel;
    item->LifetimeId = lifetime;    /* the tag that makes a leak visible */
    item->Active = TRUE;
    *WorkItemId = item->WorkItemId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/*
 * Cancelling a work item is not a simple flag: the item may already be in user mode, in which case the cancellation has to be reflected too.
 */
static NTSTATUS
WrCancelWorkItem(_Inout_ PWR_STATE State, _In_ ULONG WorkItemId)
{
    ULONG i;

    for (i = 0; i < State->WorkItemCount; i++) {
        PWR_WORKITEM item = &State->WorkItems[i];

        if (item->WorkItemId != WorkItemId || !item->Active) {
            continue;
        }
        if (item->Completed) {
            return STATUS_UNSUCCESSFUL;     /* too late: it already finished */
        }
        item->Cancelled = TRUE;
        /* Reflect the cancellation on the dedicated channel, never the I/O one. */
        (VOID)WrReflect(State, item->DeviceId, WrChannelCancel);
        (VOID)g_CancelWorkItem;
        return STATUS_CANCELLED;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Devices                                                           */
/* ------------------------------------------------------------------ */

/*
 * A UMDF device is a kernel device node whose I/O is reflected; the lifetime id exists so that an instance freed while still referenced can be spotted rather than
 * silently corrupting memory.
 */
static NTSTATUS
WrAddDevice(_Inout_ PWR_STATE State, _In_ ULONG64 LifetimeId, _Out_ PULONG DeviceId)
{
    KIRQL irql;
    PWR_DEVICE device;

    KeAcquireSpinLock(&State->Lock, &irql);
    for (ULONG i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].LifetimeId == LifetimeId) {
            /* The same lifetime cannot be handed out twice. */
            State->LeakedLifetimes++;
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_UNSUCCESSFUL;
        }
    }
    if (State->DeviceCount >= WR_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceId = State->DeviceCount;
    device->LifetimeId = LifetimeId;
    device->PnpPresent = TRUE;
    *DeviceId = device->DeviceId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_CancelPort;
    (VOID)g_IoPort;
    (VOID)g_NonStatePort;
    (VOID)g_SystemPort;
    (VOID)g_ValueLifetimeId;
    (VOID)g_CreateContext;
    (VOID)g_FdoContextStorage;
    (VOID)g_PnpTracker;
    (VOID)g_TargetRegistration;
    (VOID)g_SourceLpc;
    (VOID)g_SourceObject;
    return STATUS_SUCCESS;
}

static NTSTATUS
WrRegisterTarget(_Inout_ PWR_STATE State, _In_ ULONG DeviceId)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceId != DeviceId) {
            continue;
        }
        State->Devices[i].TargetRegistered = TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * A physical removal must invalidate everything in flight for the device, because user mode will never answer a request for a device that is gone.
 */
static VOID
WrOnPnpRemove(_Inout_ PWR_STATE State, _In_ ULONG DeviceId)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceId != DeviceId) {
            continue;
        }
        State->Devices[i].PnpPresent = FALSE;
        State->PnpRemovals++;
        for (ULONG w = 0; w < State->WorkItemCount; w++) {
            if (State->WorkItems[w].DeviceId == DeviceId && State->WorkItems[w].Active) {
                State->WorkItems[w].Cancelled = TRUE;
                State->WorkItems[w].Active = FALSE;
            }
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
WrPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG workItemId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wr, sizeof(g_Wr));
    KeInitializeSpinLock(&g_Wr.Lock);
    ExInitializeRundownProtection(&g_Wr.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wr.Self = deviceObject;

    /* A reflected I/O, a work item queued and cancelled on the dedicated channel, then the device is removed and everything in flight dies with it. */
    (VOID)WrAddDevice(&g_Wr, 0x1000, &deviceId);
    (VOID)WrRegisterTarget(&g_Wr, deviceId);
    (VOID)WrReflect(&g_Wr, deviceId, WrChannelIo);
    (VOID)WrReflect(&g_Wr, deviceId, WrChannelNonStateChanging);
    (VOID)WrQueueWorkItem(&g_Wr, deviceId, WrChannelIo, &workItemId);
    (VOID)WrCancelWorkItem(&g_Wr, workItemId);
    WrOnPnpRemove(&g_Wr, deviceId);
    (VOID)WrReflect(&g_Wr, deviceId, WrChannelIo);   /* refused: device gone */

    /* The LPC message format, the port dispatch and the WUDFHost protocol are GAPs: the UMDF headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WrPassThrough;
    return STATUS_SUCCESS;
}
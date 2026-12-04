/*
 * vkrnlintvsc.c — Clean-room C reimplementation of Microsoft's vkrnlintvsc.sys
 *                  ("Microsoft Hyper-V NT Kernel Integration VSC Driver"
 *                   10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Hyper-V NT Kernel Integration VSC Driver";
 *    four DLLs - ntoskrnl, HAL, vmbkmcl and WDFLDR (KMDF).
 * 2. vmbkmcl is the judgement: the VMbus Kernel Mode Client Library is what every VMBus
 *    client in this project imports. Its presence means this driver is a VSC - a
 *    Virtual Service Client - whose VSP lives on the host side.
 * 3. The only two substantive strings name what it provides: CrossVmEvent and
 *    CrossVmMutant. So it offers the kernel's EVENT and MUTANT primitives ACROSS A VM
 *    BOUNDARY: one virtual machine can signal another, and two machines can hold a
 *    mutex over a shared resource. The uses are host/guest coordination (the host
 *    signalling a guest about a configuration change), guest-to-guest sharing (a shared
 *    VHDX or memory page) and sandbox boundaries. "NT Kernel Integration" says the
 *    semantics match KEVENT and KMUTANT - only the scope now crosses the hypervisor.
 * 4. The hard part is the failure mode, and it is not deadlock but DISAPPEARANCE: if the
 *    host crashes, a guest's mutex is never released; if a guest is paused, a signal has
 *    nowhere to land. So these primitives must carry abandonment semantics, unlike a
 *    local mutex which can simply wait. pdc faces the same shape of problem with its
 *    activators - the requester may vanish.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The VMBus channel protocol.
 *  - Where the state actually lives (a host-shared mapping?).
 *  - Handling a vanished peer.
 *  - Whether the recursion semantics of KMUTANT are reproduced.
 *  - The namespace across several guests.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ABANDONED
#define STATUS_ABANDONED ((NTSTATUS)0x00000080L)
#endif
#ifndef STATUS_TIMEOUT
#define STATUS_TIMEOUT ((NTSTATUS)0x00000102L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define VK_POOL_TAG 0x6b766476u   /* 'vdvk' */
#define VK_MAX_OBJECTS 16

/* Observed strings. */
static const WCHAR g_EventName[] = L"CrossVmEvent";
static const WCHAR g_MutantName[] = L"CrossVmMutant";

typedef enum _VK_KIND {
    VkKindEvent = 0,
    VkKindMutant
} VK_KIND;

/* One cross-VM synchronisation object. The state lives where both sides can see it,
 * which is the host - hence the gap. */
typedef struct _VK_OBJECT {
    ULONG       ObjectId;
    VK_KIND     Kind;
    WCHAR       Name[32];
    ULONG       OwnerVmId;          /* mutants only */
    ULONG       RecursionCount;     /* mutants: NT mutexes are recursive */
    BOOLEAN     Signaled;
    BOOLEAN     Abandoned;          /* the peer went away */
    BOOLEAN     InUse;
} VK_OBJECT, *PVK_OBJECT;

typedef struct _VK_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VK_OBJECT       Objects[VK_MAX_OBJECTS];
    ULONG           ObjectCount;
    ULONG           LocalVmId;
    ULONG           SignalsDelivered;
    ULONG           Abandonments;
    BOOLEAN         ChannelOpen;
    EX_RUNDOWN_REF  Rundown;
} VK_STATE, *PVK_STATE;

static VK_STATE g_Vk;

/* ------------------------------------------------------------------ */
/* Objects                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS
VkCreateObject(_Inout_ PVK_STATE State, _In_ VK_KIND Kind, _In_ PCWSTR Name,
               _Out_ PULONG ObjectId)
{
    KIRQL irql;
    PVK_OBJECT object;
    ULONG i;

    if (!State->ChannelOpen) {
        return STATUS_UNSUCCESSFUL;     /* no VMBus channel, no cross-VM object */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ObjectCount >= VK_MAX_OBJECTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    object = &State->Objects[State->ObjectCount++];
    RtlZeroMemory(object, sizeof(*object));
    object->ObjectId = State->ObjectCount;
    object->Kind = Kind;
    for (i = 0; i < 31 && Name[i] != L'\0'; i++) {
        object->Name[i] = Name[i];
    }
    object->InUse = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    if (Kind == VkKindEvent) {
        (VOID)g_EventName;
    } else {
        (VOID)g_MutantName;
    }
    *ObjectId = object->ObjectId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Event semantics                                                   */
/* ------------------------------------------------------------------ */

/*
 * Signal is the half that crosses the boundary; the local side just records state.
 * GAP: the VMBus message that carries the signal to the peer.
 */
static NTSTATUS
VkSignalEvent(_Inout_ PVK_STATE State, _In_ ULONG ObjectId)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        if (State->Objects[i].ObjectId == ObjectId &&
            State->Objects[i].Kind == VkKindEvent && State->Objects[i].InUse) {
            State->Objects[i].Signaled = TRUE;
            State->SignalsDelivered++;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_UNSUCCESSFUL;
}

/*
 * An abandoned event is reported as ABANDONED rather than success, so the waiter knows
 * the peer is gone instead of assuming a normal wake.
 */
static NTSTATUS
VkWaitEvent(_Inout_ PVK_STATE State, _In_ ULONG ObjectId)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        PVK_OBJECT object = &State->Objects[i];

        if (object->ObjectId != ObjectId || object->Kind != VkKindEvent ||
            !object->InUse) {
            continue;
        }
        if (object->Abandoned) {
            return STATUS_ABANDONED;
        }
        if (object->Signaled) {
            object->Signaled = FALSE;
            return STATUS_SUCCESS;
        }
        return STATUS_TIMEOUT;          /* GAP: a real wait with a timeout */
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Mutant semantics                                                  */
/* ------------------------------------------------------------------ */

/*
 * NT mutexes are recursive and owned. Across a VM boundary the ownership has to be a
 * VM id, and the recursion count lives host-side so both machines agree on it.
 * GAP: where that shared state physically lives.
 */
static NTSTATUS
VkAcquireMutant(_Inout_ PVK_STATE State, _In_ ULONG ObjectId)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        PVK_OBJECT object = &State->Objects[i];

        if (object->ObjectId != ObjectId || object->Kind != VkKindMutant ||
            !object->InUse) {
            continue;
        }
        if (object->Abandoned) {
            /* Take ownership and report the abandonment: an NT mutex acquired after
             * abandonment is valid but the caller must be told. */
            object->OwnerVmId = State->LocalVmId;
            object->RecursionCount = 1;
            object->Abandoned = FALSE;
            State->Abandonments++;
            return STATUS_ABANDONED;
        }
        if (object->OwnerVmId == 0) {
            object->OwnerVmId = State->LocalVmId;
            object->RecursionCount = 1;
            return STATUS_SUCCESS;
        }
        if (object->OwnerVmId == State->LocalVmId) {
            object->RecursionCount++;   /* recursive acquire by the owner */
            return STATUS_SUCCESS;
        }
        return STATUS_TIMEOUT;          /* held by the other side */
    }
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS
VkReleaseMutant(_Inout_ PVK_STATE State, _In_ ULONG ObjectId)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        PVK_OBJECT object = &State->Objects[i];

        if (object->ObjectId != ObjectId || object->Kind != VkKindMutant ||
            !object->InUse) {
            continue;
        }
        if (object->OwnerVmId != State->LocalVmId) {
            return STATUS_UNSUCCESSFUL;     /* not the owner */
        }
        if (object->RecursionCount > 1) {
            object->RecursionCount--;
            return STATUS_SUCCESS;
        }
        object->RecursionCount = 0;
        object->OwnerVmId = 0;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Peer disappearance                                                */
/* ------------------------------------------------------------------ */

/*
 * The failure mode here is not deadlock but disappearance: a paused or crashed peer
 * never releases. Marking its objects abandoned is what turns an indefinite wait into a
 * reportable condition.
 */
static VOID
VkAbandonPeerObjects(_Inout_ PVK_STATE State, _In_ ULONG PeerVmId)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        PVK_OBJECT object = &State->Objects[i];

        if (!object->InUse) {
            continue;
        }
        if (object->Kind == VkKindMutant && object->OwnerVmId == PeerVmId) {
            object->Abandoned = TRUE;
            State->Abandonments++;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VkPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG eventId = 0;
    ULONG mutantId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vk, sizeof(g_Vk));
    KeInitializeSpinLock(&g_Vk.Lock);
    ExInitializeRundownProtection(&g_Vk.Rundown);
    g_Vk.LocalVmId = 1;                 /* this guest */
    g_Vk.ChannelOpen = TRUE;            /* GAP: the VMBus channel open via vmbkmcl */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vk.Self = deviceObject;

    (VOID)VkCreateObject(&g_Vk, VkKindEvent, L"CrossVmEvent", &eventId);
    (VOID)VkSignalEvent(&g_Vk, eventId);
    (VOID)VkWaitEvent(&g_Vk, eventId);

    (VOID)VkCreateObject(&g_Vk, VkKindMutant, L"CrossVmMutant", &mutantId);
    (VOID)VkAcquireMutant(&g_Vk, mutantId);
    (VOID)VkAcquireMutant(&g_Vk, mutantId);
    (VOID)VkReleaseMutant(&g_Vk, mutantId);
    (VOID)VkReleaseMutant(&g_Vk, mutantId);
    VkAbandonPeerObjects(&g_Vk, 2);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VkPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VkPassThrough;
    return STATUS_SUCCESS;
}
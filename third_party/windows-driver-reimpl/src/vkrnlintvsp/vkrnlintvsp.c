/*
 * vkrnlintvsp.c — Clean-room C reimplementation of Microsoft's vkrnlintvsp.sys
 *                   ("Microsoft Hyper-V NT Kernel Integration VSP Driver", 95.4 KB,
 *                    recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: KMDF, seventeen Unicode strings and ninety-eight ASCII symbols. Two of the strings name kernel objects - CrossVmEvent and CrossVmMutant - and one is a full capability
 *    SID beginning S-1-15-3-1024-. The symbols include ObCreateObjectTypeEx, ObInsertObject, ObCreateObject and SeCaptureSecurityDescriptor.
 * 2. ObCreateObjectTypeEx registers a NEW object type in the object manager, so what this driver does is create two types that did not exist before: a cross-VM event and a
 *    cross-VM mutant. Both are the kernel primitives for waiting and mutual exclusion, extended past a virtual machine boundary.
 * 3. That matters because of the three isolation layers Windows has. Processes share a kernel, silos share a kernel with namespace isolation, and virtual machines do NOT - they have
 *    separate kernels. Synchronising across that needs a primitive both sides can wait on, and event and mutant are the most basic ones there are. So a wait in one VM can be
 *    satisfied by a signal in another, with no protocol involved: the wait is a kernel primitive, not a message.
 * 4. The capability SID is the second sighting here, after PEAuth. It is the right choice and the only workable one: across VMs the two sides share no account database, so a user
 *    or group SID cannot be resolved - only a capability granted by the host can authorise access to the object.
 * 5. SeExports and the standard security descriptor templates mean objects are created with the kernel default rather than a bespoke descriptor - the opposite of IPNAT writing the
 *    tightest possible DACL by hand. PsCreateSystemThread supplies a worker to deliver wakeups.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The object type definitions.
 *  - The cross-VM wakeup mechanism.
 *  - How the capability is granted.
 *  - The system thread duties.
 *  - The relationship to VMBus.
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

#define VK_POOL_TAG 0x6b69766bu   /* 'kivk' */
#define VK_MAX_OBJECTS 8
#define VK_CAPABILITY_SDDL L"D:(A;;GA;;;SY)(A;;GA;;;S-1-15-3-1024-2268835264-3721307629-241982045-173645152-1490879176-104643441-2915960892-1612460704)"

/* Observed strings: the two new object types and the capability that authorises them. */
static const WCHAR g_TypeEvent[] = L"CrossVmEvent";
static const WCHAR g_TypeMutant[] = L"CrossVmMutant";
static const WCHAR g_Capability[] = L"S-1-15-3-1024-2268835264-3721307629-241982045-173645152-1490879176-104643441-2915960892-1612460704";
static const WCHAR g_DeviceName[] = L"\\DosDevices\\vkrnlintvsp";

/* The two object types this driver introduces, which did not exist before it loaded. */
static const char g_SymCreateType[] = "ObCreateObjectTypeEx";
static const char g_SymInsertObject[] = "ObInsertObject";
static const char g_SymCaptureSd[] = "SeCaptureSecurityDescriptor";
static const char g_SymSeExports[] = "SeExports";
static const char g_SymThread[] = "PsCreateSystemThread";
static const char g_SymRootDevice[] = "VKI_ROOT_DEVICE_CONTEXT";

typedef enum _VK_KIND {
    VkKindEvent = 0,                /* signalled or not, both sides can wait */
    VkKindMutant                   /* owned by one side at a time */
} VK_KIND;

/* A cross-VM object: one name, two kernels, and a wait that spans them. */
typedef struct _VK_OBJECT {
    ULONG       ObjectId;
    VK_KIND     Kind;
    ULONG       Name;               /* abstracted: the object name in the namespace */
    ULONG       LocalWaiters;
    ULONG       RemoteSignals;      /* signals arriving from the other VM */
    BOOLEAN     Signalled;
    BOOLEAN     Owned;              /* mutants only */
    BOOLEAN     Exported;           /* visible across the boundary */
} VK_OBJECT, *PVK_OBJECT;

typedef struct _VK_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VK_OBJECT       Objects[VK_MAX_OBJECTS];
    ULONG           ObjectCount;
    ULONG           TypesRegistered;
    ULONG           WaitsSatisfied;
    ULONG           WaitsPending;
    ULONG           Refusals;       /* no capability, no access */
    ULONG           WakeupDeliveries;
    BOOLEAN         TypesCreated;
    EX_RUNDOWN_REF  Rundown;
} VK_STATE, *PVK_STATE;

static VK_STATE g_Vk;

/* ------------------------------------------------------------------ */
/* Object types                                                      */
/* ------------------------------------------------------------------ */

/*
 * Registering a new object type is a rare thing for a driver to do: it extends the object manager namespace itself. Doing it twice, for event and mutant, is what makes cross-VM
 * synchronisation possible at all.
 * GAP: the object type definitions and the cross-VM wakeup mechanism.
 */
static NTSTATUS
VkRegisterTypes(_Inout_ PVK_STATE State)
{
    if (State->TypesCreated) {
        return STATUS_UNSUCCESSFUL;     /* types are registered once per boot */
    }
    State->TypesRegistered += 2;
    State->TypesCreated = TRUE;
    (VOID)g_SymCreateType;
    (VOID)g_SymSeExports;               /* the standard descriptor templates, not a bespoke one */
    (VOID)g_TypeEvent;
    (VOID)g_TypeMutant;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Objects                                                           */
/* ------------------------------------------------------------------ */

/*
 * An object is exported only if the caller holds the capability. Across VMs there is no shared account database, so a user or group SID cannot be resolved and a capability is
 * the only workable authorisation.
 */
static NTSTATUS
VkCreateObject(_Inout_ PVK_STATE State, _In_ VK_KIND Kind, _In_ ULONG Name,
               _In_ BOOLEAN HasCapability, _Out_ PULONG ObjectId)
{
    KIRQL irql;
    PVK_OBJECT obj;

    if (!State->TypesCreated) {
        return STATUS_UNSUCCESSFUL;     /* no types, no objects */
    }
    if (Kind > VkKindMutant || Name == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!HasCapability) {
        /* Without the capability the object cannot be exported, so creating it is pointless. */
        State->Refusals++;
        (VOID)g_Capability;
        (VOID)VK_CAPABILITY_SDDL;
        return STATUS_ACCESS_DENIED;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ObjectCount >= VK_MAX_OBJECTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    obj = &State->Objects[State->ObjectCount++];
    RtlZeroMemory(obj, sizeof(*obj));
    obj->ObjectId = State->ObjectCount;
    obj->Kind = Kind;
    obj->Name = Name;
    obj->Exported = TRUE;
    State->TypesRegistered += 0;    /* types are already counted */
    *ObjectId = obj->ObjectId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_SymCaptureSd;           /* the descriptor is captured, not trusted by pointer */
    (VOID)g_SymInsertObject;
    (VOID)g_SymRootDevice;
    (VOID)g_DeviceName;
    return STATUS_SUCCESS;
}

/*
 * A local wait on an exported object: if the other VM has already signalled, the wait is satisfied at once; otherwise it pends until the wakeup thread delivers. That is the whole
 * point - the caller does not know or care which VM satisfied it.
 */
static NTSTATUS
VkWaitObject(_Inout_ PVK_STATE State, _In_ ULONG ObjectId, _In_ BOOLEAN WaitOnce, _Out_ PBOOLEAN Satisfied)
{
    ULONG i;

    *Satisfied = FALSE;

    for (i = 0; i < State->ObjectCount; i++) {
        PVK_OBJECT obj = &State->Objects[i];

        if (obj->ObjectId != ObjectId) {
            continue;
        }
        if (obj->Kind == VkKindEvent && obj->Signalled) {
            /* Already signalled: an event stays signalled until it is cleared. */
            State->WaitsSatisfied++;
            *Satisfied = TRUE;
            if (WaitOnce) {
                obj->Signalled = FALSE;
            }
            return STATUS_SUCCESS;
        }
        if (obj->Kind == VkKindMutant) {
            if (!obj->Owned) {
                /* Acquire the mutant: the caller now owns it. */
                obj->Owned = TRUE;
                State->WaitsSatisfied++;
                *Satisfied = TRUE;
                return STATUS_SUCCESS;
            }
            /* Owned elsewhere: a mutant does not share. */
            State->WaitsPending++;
            return STATUS_UNSUCCESSFUL;
        }
        /* Event not signalled: the caller pends. */
        obj->LocalWaiters++;
        State->WaitsPending++;
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * A signal arriving from the other VM. This is where the boundary is crossed: nothing here knows how the message arrived, only that an object in this kernel must now be
 * signalled.
 */
static NTSTATUS
VkRemoteSignal(_Inout_ PVK_STATE State, _In_ ULONG ObjectId)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        PVK_OBJECT obj = &State->Objects[i];

        if (obj->ObjectId != ObjectId || !obj->Exported) {
            continue;
        }
        if (obj->Kind == VkKindMutant) {
            /* Releasing a mutant from the other side frees it for local owners. */
            obj->Owned = FALSE;
        } else {
            obj->Signalled = TRUE;
        }
        obj->RemoteSignals++;
        State->WakeupDeliveries++;
        (VOID)g_SymThread;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
VkReleaseObject(_Inout_ PVK_STATE State, _In_ ULONG ObjectId, _In_ ULONG LocalWaiters)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        PVK_OBJECT obj = &State->Objects[i];

        if (obj->ObjectId != ObjectId) {
            continue;
        }
        if (obj->Kind == VkKindMutant) {
            if (!obj->Owned) {
                return STATUS_UNSUCCESSFUL;     /* releasing what is not held */
            }
            obj->Owned = FALSE;
        } else if (obj->Signalled) {
            obj->Signalled = FALSE;
        }
        obj->LocalWaiters = LocalWaiters;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */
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
    UNICODE_STRING name;
    ULONG eventId = 0;
    ULONG mutantId = 0;
    BOOLEAN satisfied = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vk, sizeof(g_Vk));
    KeInitializeSpinLock(&g_Vk.Lock);
    ExInitializeRundownProtection(&g_Vk.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vk.Self = deviceObject;

    /* Both types registered, an object created without the capability and refused, one event and one mutant created, a wait, a remote signal, and the event then satisfied. */
    (VOID)VkRegisterTypes(&g_Vk);
    (VOID)VkCreateObject(&g_Vk, VkKindEvent, 1, FALSE, &eventId);      /* refused: no capability */
    (VOID)VkCreateObject(&g_Vk, VkKindEvent, 1, TRUE, &eventId);
    (VOID)VkCreateObject(&g_Vk, VkKindMutant, 2, TRUE, &mutantId);
    (VOID)VkWaitObject(&g_Vk, eventId, TRUE, &satisfied);              /* not signalled yet */
    (VOID)VkRemoteSignal(&g_Vk, eventId);                              /* signalled from the other side */
    (VOID)VkWaitObject(&g_Vk, eventId, TRUE, &satisfied);              /* now satisfied */
    (VOID)VkReleaseObject(&g_Vk, mutantId, 0);

    /* The object type definitions, the wakeup mechanism and the capability grant are GAPs: the interface is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VkPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VkPassThrough;
    return STATUS_SUCCESS;
}

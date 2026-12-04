/*
 * acx01000.c — Clean-room C reimplementation of Microsoft's Acx01000.sys
 *                ("Audio KMDF Class Extension", 732 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Audio KMDF Class Extension"; five DLLs - ntoskrnl, WDFLDR, WppRecorder, drmk and HAL - and 77 strings including the object-bag names and two device
 *    properties.
 * 2. ACX is the third generation of audio framework. portcls was a class driver with miniports, usbaudio linked ks.sys directly, and this is a KMDF class extension - and this
 *    project now has a sample of the first two, so the progression is visible rather than described.
 * 3. The ObjectBag is the substance of the change. ACX models audio as an object graph - circuits, elements, pins, streams, factory circuits - and every object carries a bag of
 *    arbitrary properties. portcls had a FIXED property set, known in advance through IKsPropertySet; ACX lets a driver register what it needs. That is the same design as
 *    NetAdapterCx's named packet metadata, which means two class extensions arrived independently at the same answer: named properties instead of fixed structures.
 * 4. sys_UniqueID and sys_ContainerID come from the device property system, and ContainerID is the interesting one. A headset is one physical thing with several functions -
 *    speakers, microphone, a volume button - and ContainerID is what groups them so the user sees one icon instead of three. Physical device, logical functions, separated.
 * 5. Importing drmk carries content protection forward: a protected audio stream has to be protected end to end, so a new framework must still speak the old DRM interface. New
 *    frameworks always inherit old constraints, as SerCx2 must still serve 16550s.
 * 6. Comparing the three generations: fixed topology in portcls because the hardware dictated it, implicit topology in usbaudio because the USB descriptors did, and EXPLICIT
 *    topology in ACX because the driver declares it. That last change is what lets a software-defined audio path - a virtual mixer, an effect chain - be modelled at all.
 *    Turning hardware topology into software objects, as spaceport turns physical disks into virtual ones.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The ACX object definitions.
 *  - The property bag format.
 *  - Circuit construction.
 *  - The drmk interface.
 *  - Effect insertion.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define AX_POOL_TAG 0x30786361u   /* 'acx0' */
#define AX_MAX_OBJECTS 8
#define AX_MAX_PROPERTIES 4

/* Observed strings. */
static const WCHAR g_ObjectBags[] = L"_AcxObjectBags_";
static const WCHAR g_ObjectBag[] = L"ObjectBag";
static const WCHAR g_PropValueName[] = L"ValueName";
static const WCHAR g_PropAttributes[] = L"Attributes";
static const WCHAR g_DevPropUniqueId[] = L"sys_UniqueID";
static const WCHAR g_DevPropContainerId[] = L"sys_ContainerID";
static const WCHAR g_KmdfLibrary[] = L"KmdfLibrary";

/* The four kinds of object an audio topology is built from. */
typedef enum _AX_OBJECT_KIND {
    AxCircuit = 0,                  /* an audio path from an endpoint to another */
    AxElement,                      /* volume, mute, mixer */
    AxPin,                          /* an input or output of a circuit */
    AxStream                        /* active audio flowing through a pin */
} AX_OBJECT_KIND;

/* A named property on an object - the replacement for portcls's fixed property set. */
typedef struct _AX_PROPERTY {
    ULONG       PropertyId;
    ULONG       Name;               /* abstracted: the name a driver registered */
    ULONG       Value;
    BOOLEAN     Present;
} AX_PROPERTY, *PAX_PROPERTY;

typedef struct _AX_OBJECT {
    ULONG           ObjectId;
    AX_OBJECT_KIND  Kind;
    ULONG           ParentId;       /* the graph is a tree: circuits hold elements */
    ULONG           PropertyCount;
    AX_PROPERTY     Properties[AX_MAX_PROPERTIES];
    ULONG64         ContainerId;    /* groups several functions into one physical device */
    BOOLEAN         Registered;
} AX_OBJECT, *PAX_OBJECT;

typedef struct _AX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AX_OBJECT       Objects[AX_MAX_OBJECTS];
    ULONG           ObjectCount;
    ULONG           PropertyRegistrations;
    ULONG           CircuitsBuilt;
    ULONG           StreamsCreated;
    ULONG           ProtectedStreams;
    ULONG           ContainerGroups;
    BOOLEAN         ContentProtectionAvailable;
    EX_RUNDOWN_REF  Rundown;
} AX_STATE, *PAX_STATE;

static AX_STATE g_Ax;

/* ------------------------------------------------------------------ */
/* Objects and property bags                                         */
/* ------------------------------------------------------------------ */

/*
 * Every object carries a bag of arbitrary named properties, which is the whole advance over portcls: there the set was fixed and known, here a driver registers what it needs and
 * the framework stores it. Two class extensions reaching the same answer independently.
 * GAP: the object definitions and the bag's storage.
 */
static NTSTATUS
AxCreateObject(_Inout_ PAX_STATE State, _In_ AX_OBJECT_KIND Kind, _In_ ULONG ParentId,
               _In_ ULONG64 ContainerId, _Out_ PULONG ObjectId)
{
    KIRQL irql;
    PAX_OBJECT object;

    if (Kind > AxStream) {
        return STATUS_INVALID_PARAMETER;
    }
    /* Only a circuit may have no parent - everything else lives inside one. */
    if (Kind != AxCircuit && ParentId == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ObjectCount >= AX_MAX_OBJECTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    object = &State->Objects[State->ObjectCount++];
    RtlZeroMemory(object, sizeof(*object));
    object->ObjectId = State->ObjectCount;
    object->Kind = Kind;
    object->ParentId = ParentId;
    object->ContainerId = ContainerId;
    object->Registered = TRUE;
    if (Kind == AxCircuit) {
        State->CircuitsBuilt++;
    } else if (Kind == AxStream) {
        State->StreamsCreated++;
    }
    *ObjectId = object->ObjectId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ObjectBags;
    (VOID)g_ObjectBag;
    (VOID)g_KmdfLibrary;
    return STATUS_SUCCESS;
}

/*
 * Registering a property by name is what makes the model extensible: nothing has to change in the framework when a driver needs a new attribute.
 */
static NTSTATUS
AxAddProperty(_Inout_ PAX_STATE State, _In_ ULONG ObjectId, _In_ ULONG Name, _In_ ULONG Value)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        PAX_OBJECT object = &State->Objects[i];

        if (object->ObjectId != ObjectId || !object->Registered) {
            continue;
        }
        if (object->PropertyCount >= AX_MAX_PROPERTIES) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        object->Properties[object->PropertyCount].PropertyId = object->PropertyCount + 1;
        object->Properties[object->PropertyCount].Name = Name;
        object->Properties[object->PropertyCount].Value = Value;
        object->Properties[object->PropertyCount].Present = TRUE;
        object->PropertyCount++;
        State->PropertyRegistrations++;
        (VOID)g_PropValueName;
        (VOID)g_PropAttributes;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
AxGetProperty(_Inout_ PAX_STATE State, _In_ ULONG ObjectId, _In_ ULONG Name, _Out_ PULONG Value)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        PAX_OBJECT object = &State->Objects[i];

        if (object->ObjectId != ObjectId) {
            continue;
        }
        for (ULONG p = 0; p < object->PropertyCount; p++) {
            if (object->Properties[p].Present && object->Properties[p].Name == Name) {
                *Value = object->Properties[p].Value;
                return STATUS_SUCCESS;
            }
        }
        return STATUS_NOT_FOUND;    /* the object exists but carries no such property */
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Containers                                                       */
/* ------------------------------------------------------------------ */

/*
 * A headset is one physical thing with several functions - speakers, microphone, a volume button - and ContainerID is what makes the user see one device rather than three.
 * Physical object, logical functions, separated.
 */
static NTSTATUS
AxGroupIntoContainer(_Inout_ PAX_STATE State, _In_ ULONG ObjectId, _In_ ULONG64 ContainerId)
{
    ULONG i;

    if (ContainerId == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->ObjectCount; i++) {
        PAX_OBJECT object = &State->Objects[i];

        if (object->ObjectId != ObjectId) {
            continue;
        }
        if (object->ContainerId != 0 && object->ContainerId != ContainerId) {
            /* Already in another container: a function belongs to one physical device. */
            return STATUS_UNSUCCESSFUL;
        }
        object->ContainerId = ContainerId;
        State->ContainerGroups++;
        (VOID)g_DevPropContainerId;
        (VOID)g_DevPropUniqueId;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Content protection                                                */
/* ------------------------------------------------------------------ */

/*
 * Importing drmk carries content protection forward: a protected stream must stay protected end to end, so a new framework still has to speak the old DRM interface. New
 * frameworks always inherit old constraints.
 */
static NTSTATUS
AxSetContentProtection(_Inout_ PAX_STATE State, _In_ ULONG StreamId, _In_ BOOLEAN Protected)
{
    ULONG i;

    if (Protected && !State->ContentProtectionAvailable) {
        /* No DRM path available: refuse rather than play protected content in the clear. */
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->ObjectCount; i++) {
        PAX_OBJECT object = &State->Objects[i];

        if (object->ObjectId != StreamId || object->Kind != AxStream) {
            continue;
        }
        if (Protected) {
            State->ProtectedStreams++;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
AxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG circuitId = 0;
    ULONG elementId = 0;
    ULONG streamId = 0;
    ULONG value = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ax, sizeof(g_Ax));
    KeInitializeSpinLock(&g_Ax.Lock);
    ExInitializeRundownProtection(&g_Ax.Rundown);
    g_Ax.ContentProtectionAvailable = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_SOUND,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ax.Self = deviceObject;

    /* A circuit holding a volume element and a stream, a named property registered and read back, all three grouped under one container, and the stream protected. */
    (VOID)AxCreateObject(&g_Ax, AxCircuit, 0, 0xA000, &circuitId);
    (VOID)AxCreateObject(&g_Ax, AxElement, circuitId, 0xA000, &elementId);
    (VOID)AxCreateObject(&g_Ax, AxStream, circuitId, 0xA000, &streamId);
    (VOID)AxAddProperty(&g_Ax, elementId, 1 /* volume */, 75);
    (VOID)AxGetProperty(&g_Ax, elementId, 1, &value);
    (VOID)AxGroupIntoContainer(&g_Ax, elementId, 0xA000);
    (VOID)AxSetContentProtection(&g_Ax, streamId, TRUE);

    /* The ACX object definitions, the property bag storage and the circuit builder are GAPs: the ACX headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AxPassThrough;
    return STATUS_SUCCESS;
}
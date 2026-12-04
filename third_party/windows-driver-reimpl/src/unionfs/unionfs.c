/*
 * unionfs.c — Clean-room C reimplementation of Microsoft's UnionFS.sys
 *              ("Union Filesystem Driver", 499 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Union Filesystem Driver"; three DLLs - ntoskrnl, FLTMGR and the globmerger API set, which appears in this project for the first time. Strings include a
 *    port name, a layer-relative path, tombstones and an error about bypassing files from a layer.
 * 2. globmerger is the global merger, the kernel abstraction for presenting several directories as one, and this is its user. Windows containers build their layered images on it:
 *    read-only image layers merged with a per-container writable layer, exactly Docker's model.
 * 3. _Tombstones names UnionFS's cleverest idea. A lower layer is read-only, so deleting a file there is impossible; instead a marker is placed in the upper layer meaning "this
 *    path is gone, do not look below". Without it the deletion would simply fail to take effect and the lower file would reappear. Deletion by addition.
 * 4. The cost is that tombstones accumulate - one marker per deletion - which is why they live in a directory of their own and can be collected. An inverse operation has to be
 *    reclaimable, as spaceport's journal and CLFS's containers are.
 * 5. "Bypass not supported on a file from a layer" is a correctness ruling, not a security one. Bypassing the filter stack is a performance optimisation, but a file that comes
 *    from a layer is shared and read-only, so skipping the merge logic would show an incomplete view. Optimisation loses to correctness, and the refusal says so.
 * 6. Seven kinds of file system now appear here - journalled, copy-on-write, FAT, read-only optical, network, placeholder-based and now layered - and this is the only one that
 *    stores no data at all. It is purely a view, which proves a file system need not be a store.
 * 7. Note UvmLayerRelativePath: layer paths are relative to a utility VM, so the same storage abstraction serves both container isolation modes, the shared-kernel Windows
 *    container and the separate-kernel Hyper-V container. Storage abstraction is independent of the isolation mechanism above it.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The layer format and ordering.
 *  - The tombstone representation.
 *  - The globmerger interface.
 *  - The UnionfsPort protocol.
 *  - Container integration.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_OBJECT_NAME_NOT_FOUND
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define UF_POOL_TAG 0x73666e75u   /* 'unfs' */
#define UF_MAX_LAYERS 4
#define UF_MAX_ENTRIES 8

/* Observed strings. */
static const WCHAR g_ControlKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control";
static const WCHAR g_VolumePrefix[] = L"\\??\\Volume";
static const WCHAR g_PortName[] = L"\\UnionfsPort";
static const WCHAR g_ErrBypassLayer[] = L"Bypass not supported on a file from a layer";
static const WCHAR g_ValueBootContainer[] = L"BootContainerGuid";
static const WCHAR g_ValueUvmLayerPath[] = L"UvmLayerRelativePath";
static const WCHAR g_ValueCompositeBoot[] = L"CompositefsBoot";
static const WCHAR g_TombstoneDir[] = L"_Tombstones";
static const WCHAR g_TombstoneStore[] = L"UfsTombstones";
static const WCHAR g_SystemVolumeInfo[] = L"System Volume Information";
static const WCHAR g_FileNameUnavailable[] = L"File Name Unavailable";

/* Layers are ordered: later ones shadow earlier ones, and a tombstone shadows everything below it. */
typedef enum _UF_LAYER_KIND {
    UfLayerReadOnly = 0,            /* an image layer: cannot be modified at all */
    UfLayerWritable                 /* the container's own layer */
} UF_LAYER_KIND;

typedef struct _UF_LAYER {
    ULONG           LayerId;
    UF_LAYER_KIND   Kind;
    ULONG           Precedence;     /* higher shadows lower */
    ULONG           Tombstones;
    ULONG           FilesShadowed;
    BOOLEAN         Active;
} UF_LAYER, *PUF_LAYER;

/* A tombstone: the only way to delete something that lives in a read-only layer. */
typedef struct _UF_TOMBSTONE {
    ULONG       TombstoneId;
    ULONG       PathHash;
    ULONG       LayerId;            /* the writable layer that holds the marker */
    ULONG       Hits;
    BOOLEAN     Valid;
} UF_TOMBSTONE, *PUF_TOMBSTONE;

typedef struct _UF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UF_LAYER        Layers[UF_MAX_LAYERS];
    ULONG           LayerCount;
    UF_TOMBSTONE    Tombstones[UF_MAX_ENTRIES];
    ULONG           TombstoneCount;
    ULONG           Lookups;
    ULONG           BypassRefusals;
    ULONG           ShadowedFiles;
    ULONG           PortMessages;
    EX_RUNDOWN_REF  Rundown;
} UF_STATE, *PUF_STATE;

static UF_STATE g_Uf;

/* ------------------------------------------------------------------ */
/* Layers                                                            */
/* ------------------------------------------------------------------ */

/*
 * Layers stack by precedence, the writable one on top. Merging them into one view is globmerger's job; this driver decides what that view contains.
 * GAP: the globmerger interface and the layer path format relative to the utility VM.
 */
static NTSTATUS
UfAddLayer(_Inout_ PUF_STATE State, _In_ UF_LAYER_KIND Kind, _In_ ULONG Precedence,
           _Out_ PULONG LayerId)
{
    KIRQL irql;
    PUF_LAYER layer;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->LayerCount >= UF_MAX_LAYERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    /* Only one writable layer: two would make the union ambiguous. */
    for (ULONG i = 0; i < State->LayerCount; i++) {
        if (Kind == UfLayerWritable && State->Layers[i].Kind == UfLayerWritable) {
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_UNSUCCESSFUL;
        }
    }
    layer = &State->Layers[State->LayerCount++];
    RtlZeroMemory(layer, sizeof(*layer));
    layer->LayerId = State->LayerCount;
    layer->Kind = Kind;
    layer->Precedence = Precedence;
    layer->Active = TRUE;
    *LayerId = layer->LayerId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ControlKey;
    (VOID)g_VolumePrefix;
    (VOID)g_PortName;
    (VOID)g_ValueBootContainer;
    (VOID)g_ValueUvmLayerPath;
    (VOID)g_ValueCompositeBoot;
    (VOID)g_SystemVolumeInfo;
    (VOID)g_FileNameUnavailable;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Tombstones                                                        */
/* ------------------------------------------------------------------ */

/*
 * A file in a read-only layer cannot be deleted, so the deletion is recorded as a marker in the writable layer. Without that marker the file would simply reappear - deletion by
 * addition, and the reason tombstones have a directory of their own to be collected from.
 */
static NTSTATUS
UfCreateTombstone(_Inout_ PUF_STATE State, _In_ ULONG PathHash, _In_ ULONG WritableLayerId,
                  _Out_ PULONG TombstoneId)
{
    KIRQL irql;
    PUF_TOMBSTONE tombstone;
    ULONG i;
    BOOLEAN found = FALSE;
    LONG writable = -1;

    for (i = 0; i < State->LayerCount; i++) {
        if (State->Layers[i].LayerId == WritableLayerId) {
            writable = (LONG)i;
            found = TRUE;
            break;
        }
    }
    if (!found) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->Layers[writable].Kind != UfLayerWritable) {
        /* Markers can only live in the writable layer. */
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    /* Deleting twice is not an error: the marker already exists. */
    for (i = 0; i < State->TombstoneCount; i++) {
        if (State->Tombstones[i].Valid && State->Tombstones[i].PathHash == PathHash) {
            State->Tombstones[i].Hits++;
            *TombstoneId = State->Tombstones[i].TombstoneId;
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_SUCCESS;
        }
    }
    if (State->TombstoneCount >= UF_MAX_ENTRIES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    tombstone = &State->Tombstones[State->TombstoneCount++];
    RtlZeroMemory(tombstone, sizeof(*tombstone));
    tombstone->TombstoneId = State->TombstoneCount;
    tombstone->PathHash = PathHash;
    tombstone->LayerId = WritableLayerId;
    tombstone->Valid = TRUE;
    State->Layers[writable].Tombstones++;
    *TombstoneId = tombstone->TombstoneId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_TombstoneDir;
    (VOID)g_TombstoneStore;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Lookup                                                            */
/* ------------------------------------------------------------------ */

/*
 * The lookup walks layers from highest precedence down, and stops at the first tombstone - which is what makes an invisible marker behave like a real deletion.
 */
static NTSTATUS
UfLookup(_Inout_ PUF_STATE State, _In_ ULONG PathHash, _Out_ PULONG LayerId)
{
    LONG best = -1;
    ULONG bestPrecedence = 0;
    ULONG i;

    State->Lookups++;

    for (i = 0; i < State->TombstoneCount; i++) {
        if (State->Tombstones[i].Valid && State->Tombstones[i].PathHash == PathHash) {
            /* Shadowed: the marker wins over any layer below it. */
            return STATUS_OBJECT_NAME_NOT_FOUND;
        }
    }
    for (i = 0; i < State->LayerCount; i++) {
        if (!State->Layers[i].Active) {
            continue;
        }
        if (best < 0 || State->Layers[i].Precedence > bestPrecedence) {
            best = (LONG)i;
            bestPrecedence = State->Layers[i].Precedence;
        }
    }
    if (best < 0) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    *LayerId = State->Layers[best].LayerId;
    return STATUS_SUCCESS;
}

/*
 * Bypassing the filter stack is a performance win, but a file that comes from a layer is shared and read-only, so skipping the merge would show an incomplete view. Correctness
 * beats the optimisation, and the refusal is explicit.
 */
static NTSTATUS
UfRequestBypass(_Inout_ PUF_STATE State, _In_ BOOLEAN FromLayer)
{
    if (FromLayer) {
        State->BypassRefusals++;
        (VOID)g_ErrBypassLayer;
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
UfSendToService(_Inout_ PUF_STATE State, _In_ ULONG Message)
{
    State->PortMessages++;
    (VOID)Message;
    (VOID)g_PortName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
UfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG readOnlyA = 0;
    ULONG readOnlyB = 0;
    ULONG writable = 0;
    ULONG layerId = 0;
    ULONG tombstoneId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uf, sizeof(g_Uf));
    KeInitializeSpinLock(&g_Uf.Lock);
    ExInitializeRundownProtection(&g_Uf.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Uf.Self = deviceObject;

    /* Two read-only image layers and one writable layer; a file is found in the top layer, then deleted by tombstone and no longer found; bypass is refused. */
    (VOID)UfAddLayer(&g_Uf, UfLayerReadOnly, 1, &readOnlyA);
    (VOID)UfAddLayer(&g_Uf, UfLayerReadOnly, 2, &readOnlyB);
    (VOID)UfAddLayer(&g_Uf, UfLayerWritable, 3, &writable);
    (VOID)UfLookup(&g_Uf, 0xAAAA, &layerId);
    (VOID)UfCreateTombstone(&g_Uf, 0xAAAA, writable, &tombstoneId);
    (VOID)UfLookup(&g_Uf, 0xAAAA, &layerId);          /* not found: the marker shadows it */
    (VOID)UfRequestBypass(&g_Uf, TRUE);               /* refused: it came from a layer */
    (VOID)UfSendToService(&g_Uf, 1);

    /* The globmerger interface, the tombstone representation and the layer path format are GAPs: the globmerger headers are not in this header set, so they are recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UfPassThrough;
    return STATUS_SUCCESS;
}
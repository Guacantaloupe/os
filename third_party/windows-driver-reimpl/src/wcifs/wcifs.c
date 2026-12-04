/*
 * wcifs.c — Clean-room C reimplementation of Microsoft's wcifs.sys
 *            ("Windows Container Isolation FS Filter Driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Container Isolation FS Filter Driver";
 *    service group FSFilter Virtualization, depends on FltMgr. Four DLLs, 238
 *    imports: ntoskrnl (130), FLTMGR (101), WppRecorder (6), HAL (1). .text is
 *    34167 bytes with a PAGE section of 134541 - four times as much paginated
 *    code, because path resolution runs at PASSIVE_LEVEL.
 * 2. What it does: a container image is several read-only layers plus one
 *    writable layer, presented as a single merged view. wcifs is the minifilter
 *    that resolves a path to the layer it lives in and, on write, copies the file
 *    into the writable layer without changing the path the caller sees.
 * 3. Mechanism:
 *      the silo family (ten calls) - one layer map PER CONTAINER.
 *      FLTMGR (101) - five context layers, FltAttachVolume/FltOpenVolume (it opens
 *          the layer volumes itself), FltIsVolumeSnapshot (a layer may be a
 *          snapshot), and the reparse-entry pair.
 *      FsRtlChangeBackingFileObject - the redirect, the same technique luafv
 *          uses; plus FltAdjustDeviceStackSizeForIoRedirection and
 *          FltIsIoRedirectionAllowed, the same pair bindflt imports.
 *      TWO indexes: an AVL table keyed by path and a hash table
 *          (RtlCreateHashTableEx and the entry-hash-table set) keyed by handle.
 *      FsRtlSetKernelEaFile / FsRtlQueryKernelEaFile - the layer identity is
 *          stored in extended attributes.
 * 4. Strings pin down the storage: the layer lives at
 *    \Device\vmsmb\VSMB-{dcc079ae-60ba-4d07-847c-3493609c0870}\os\ - and that
 *    GUID is the SAME vSMB shared-memory section rdbss names. So the container's
 *    file system layers sit on the shared-memory SMB transport, not on a network.
 *    Wcifs.md in System Volume Information is the layer manifest; ::$DATA is the
 *    default stream syntax; there are two instances (inner and outer); the
 *    per-entry/per-flush counters (MaxEntriesStored, NumBucketLimitReached,
 *    NumFlushes) are the same bounded bucket cimfs uses. The
 *    "registratiion" typo matches bindflt exactly, which says the two share a
 *    logging template.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The layer map structures (AVL key, hash key).
 *  - The layer identity format in the reparse point / EA.
 *  - The vSMB layer access protocol.
 *  - The copy-on-write trigger and merge order.
 *  - The division of labour between the inner and outer instances.
 *  - The bucket capacity.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI PVOID NTAPI PsGetCurrentServerSilo(VOID);
NTKERNELAPI NTSTATUS NTAPI PsCreateSiloContext(_In_ PVOID Silo, _In_ ULONG Size,
                                              _In_opt_ PVOID Cleanup, _Out_ PVOID *Context);

#define WC_POOL_TAG 0x73666963u   /* 'cifs' */
#define WC_MAX_LAYERS 16
#define WC_MAX_PATHS 64
#define WC_BUCKET_MAX 64

/* Observed strings. */
static const WCHAR g_ManifestPath[] = L"\\System Volume Information\\Wcifs.md";
static const WCHAR g_DefaultStream[] = L"::$DATA";
static const WCHAR g_InstanceInner[] = L"wcifs Instance";
static const WCHAR g_InstanceOuter[] = L"wcifs Outer Instance";
static const WCHAR g_PortName[] = L"\\WcifsPort";
static const WCHAR g_VsmbRoot[] =
    L"\\Device\\vmsmb\\VSMB-{dcc079ae-60ba-4d07-847c-3493609c0870}\\os\\";
static const WCHAR g_ValueContainerMode[] = L"WCIFSContainerMode";
static const WCHAR g_ValueBootContainer[] = L"BootContainerGuid";
static const WCHAR g_BypassVeto[] = L"Bypass not supported on virtualized file";

/* Which layer a path resolves to. */
typedef enum _WC_LAYER_KIND {
    WcLayerReadOnly = 0,        /* an image layer */
    WcLayerWritable            /* the container's writable top */
} WC_LAYER_KIND;

typedef struct _WC_LAYER {
    GUID            LayerId;
    UNICODE_STRING  Root;               /* \Device\vmsmb\VSMB-{...}\os\<layer> */
    WC_LAYER_KIND   Kind;
    BOOLEAN         IsSnapshot;         /* FltIsVolumeSnapshot */
} WC_LAYER, *PWC_LAYER;

/* A resolved path -> layer mapping. */
typedef struct _WC_PATH_ENTRY {
    UNICODE_STRING  Path;
    ULONG           LayerIndex;
    BOOLEAN         InWritable;         /* already copied up */
    LIST_ENTRY      AvlLink;            /* the AVL index in the original */
    LIST_ENTRY      HashLink;           /* the hash index in the original */
} WC_PATH_ENTRY, *PWC_PATH_ENTRY;

/* The bounded bucket whose counters are in the string table. */
typedef struct _WC_BUCKET {
    ULONG   Stored;                     /* MaxEntriesStored */
    ULONG   Capacity;
    ULONG   Flushes;                    /* NumFlushes */
    ULONG   TotalFlushed;               /* TotalEntriesFlushed */
    ULONG   LimitHits;                  /* NumBucketLimitReached */
} WC_BUCKET, *PWC_BUCKET;

typedef struct _WC_CONTAINER {
    PVOID           SiloContext;        /* PsCreateSiloContext */
    GUID            ContainerId;
    WC_LAYER        Layers[WC_MAX_LAYERS];
    ULONG           LayerCount;
    LIST_ENTRY      Paths;
    ULONG           PathCount;
} WC_CONTAINER, *PWC_CONTAINER;

typedef struct _WC_STATE {
    PDRIVER_OBJECT  Self;
    PVOID           Filter;
    PVOID           ServerPort;         /* \WcifsPort */
    PVOID           InnerInstance;
    PVOID           OuterInstance;
    KSPIN_LOCK      Lock;
    WC_CONTAINER    Containers[4];
    ULONG           ContainerCount;
    WC_BUCKET       Bucket;
    UNICODE_STRING  VsmbRoot;
    BOOLEAN         ContainerMode;
    EX_RUNDOWN_REF  Rundown;
} WC_STATE, *PWC_STATE;

static WC_STATE g_Wc;

/* ------------------------------------------------------------------ */
/* Layer resolution                                                  */
/* ------------------------------------------------------------------ */

/*
 * Resolve a path to its layer: the writable top wins if the file has been copied
 * up, otherwise the topmost read-only layer that contains it.
 * GAP: the merge order across layers and the metadata that records it.
 */
static LONG
WcResolveLayer(_Inout_ PWC_CONTAINER Container, _In_ PCUNICODE_STRING Path)
{
    PLIST_ENTRY entry;

    if (Container == NULL || Path == NULL) {
        return -1;
    }

    for (entry = Container->Paths.Flink; entry != &Container->Paths; entry = entry->Flink) {
        PWC_PATH_ENTRY mapped = CONTAINING_RECORD(entry, WC_PATH_ENTRY, AvlLink);

        if (RtlEqualUnicodeString(&mapped->Path, Path, TRUE)) {
            return (LONG)mapped->LayerIndex;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Copy-on-write                                                     */
/* ------------------------------------------------------------------ */

/*
 * Writing to a read-only layer's file copies it into the writable layer first;
 * the path the caller uses never changes. FsRtlChangeBackingFileObject is what
 * performs the redirect, and the reparse entry records that this path now points
 * elsewhere.
 * GAP: the copy-up trigger and the merge order.
 */
static NTSTATUS
WcCopyUp(_Inout_ WC_CONTAINER *Container, _In_ PCUNICODE_STRING Path,
         _Out_ PULONG NewLayerIndex)
{
    PWC_PATH_ENTRY mapped;
    ULONG writable = 0;
    ULONG i;

    for (i = 0; i < Container->LayerCount; i++) {
        if (Container->Layers[i].Kind == WcLayerWritable) {
            writable = i;
            break;
        }
    }

    mapped = (PWC_PATH_ENTRY)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*mapped),
                                             WC_POOL_TAG);
    if (mapped == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(mapped, sizeof(*mapped));
    mapped->Path = *Path;
    mapped->LayerIndex = writable;
    mapped->InWritable = TRUE;

    InsertTailList(&Container->Paths, &mapped->AvlLink);
    Container->PathCount++;

    /* GAP: copy the data from the read-only layer, then
     * FsRtlChangeBackingFileObject to the writable layer's file. */
    *NewLayerIndex = writable;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Bucket buffer                                                     */
/* ------------------------------------------------------------------ */

/*
 * The same bounded bucket cimfs uses: entries accumulate, the bucket flushes when
 * full, and hitting the ceiling is counted rather than silently dropped.
 * GAP: the capacity and flush policy.
 */
static VOID
WcBucketAdd(_Inout_ PWC_STATE State)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->Bucket.Stored >= State->Bucket.Capacity) {
        State->Bucket.LimitHits++;
        State->Bucket.TotalFlushed += State->Bucket.Stored;
        State->Bucket.Stored = 0;
        State->Bucket.Flushes++;
    }
    State->Bucket.Stored++;
    KeReleaseSpinLock(&State->Lock, irql);
}

/* ------------------------------------------------------------------ */
/* Bypass IO veto                                                    */
/* ------------------------------------------------------------------ */

/*
 * Bypassing the filter on a merged path would expose one layer's raw file and
 * defeat the isolation.
 */
static BOOLEAN
WcAllowBypassIo(_In_ PCUNICODE_STRING Path)
{
    if (Path != NULL && Path->Length > 0) {
        (VOID)g_BypassVeto;
        return FALSE;
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WcCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWC_STATE state = (PWC_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    if (stack->FileObject == NULL) {
        status = STATUS_UNSUCCESSFUL;
    } else if (state->ContainerCount == 0) {
        status = STATUS_OBJECT_NAME_NOT_FOUND;
    } else {
        LONG layer = WcResolveLayer(&state->Containers[0], &stack->FileObject->FileName);
        ULONG newLayer = 0;

        if (layer < 0) {
            status = STATUS_OBJECT_NAME_NOT_FOUND;
        } else if (WcCopyUp(&state->Containers[0], &stack->FileObject->FileName, &newLayer)
                   == STATUS_SUCCESS) {
            WcBucketAdd(state);
        }
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
WcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    PWC_CONTAINER container;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wc, sizeof(g_Wc));
    KeInitializeSpinLock(&g_Wc.Lock);
    ExInitializeRundownProtection(&g_Wc.Rundown);
    g_Wc.Bucket.Capacity = 32;
    g_Wc.ContainerMode = TRUE;
    RtlInitUnicodeString(&g_Wc.VsmbRoot, (PWSTR)g_VsmbRoot);
    g_Wc.Self = DriverObject;

    /* One container with a read-only layer and a writable top. */
    container = &g_Wc.Containers[0];
    InitializeListHead(&container->Paths);
    container->Layers[0].Kind = WcLayerReadOnly;
    container->Layers[0].IsSnapshot = TRUE;
    container->Layers[0].Root = g_Wc.VsmbRoot;
    container->Layers[1].Kind = WcLayerWritable;
    container->Layers[1].Root = g_Wc.VsmbRoot;
    container->LayerCount = 2;
    g_Wc.ContainerCount = 1;

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_DISK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    (VOID)PsCreateSiloContext;
    (VOID)PsGetCurrentServerSilo;
    (VOID)WcAllowBypassIo;

    (VOID)g_ManifestPath;
    (VOID)g_DefaultStream;
    (VOID)g_InstanceInner;
    (VOID)g_InstanceOuter;
    (VOID)g_PortName;
    (VOID)g_ValueContainerMode;
    (VOID)g_ValueBootContainer;
    (VOID)&WcCopyUp;
    /* fltmgr.h and the FsRtl backing-file / EA API are absent from this header
     * set, so these are recorded rather than stubbed with invented signatures:
     *   FsRtlChangeBackingFileObject  - the copy-up redirect
     *   FltIsVolumeSnapshot           - a layer may be a snapshot
     *   FltVetoBypassIo               - the veto above
     *   FltAttachVolume               - it attaches the layer volumes itself
     *   FsRtlSetKernelEaFile          - layer identity lives in extended attributes */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WcCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WcPassThrough;
    return STATUS_SUCCESS;
}
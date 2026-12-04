/*
 * cldflt.c — Clean-room C reimplementation of Microsoft's cldflt.sys
 *            ("Cloud Files Mini Filter Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Cloud Files Mini Filter Driver"; service group
 *    FSFilter HSM (hierarchical storage management). Four DLLs: ntoskrnl, HAL,
 *    FLTMGR, cng.
 * 2. This is the kernel half of the Cloud Files API - the mechanism behind
 *    OneDrive placeholders. A cloud file appears locally with metadata and a
 *    size, but its DATA is not on disk; reading it triggers hydration.
 *    The identifier that makes it work is in the string table:
 *    {3D0CE612-FDEE-43f7-8ACA-957BEC0CCBA0} is the Cloud Files REPARSE TAG. A
 *    placeholder is a reparse point carrying that tag, which is how the filter
 *    knows "this is a cloud placeholder, not an ordinary file".
 * 3. The rest of the strings describe the on-disk state:
 *      :{3D0CE612-...}.            a named stream beside each placeholder carrying
 *                                 its metadata
 *      :{...}.Bitmap.%d.%c%c       the hydration bitmap - which blocks of the file
 *                                 are already present locally
 *      \$Extend\$Reparse:$R:$INDEX_ALLOCATION   the NTFS reparse index
 *      CldFltUpper                 there are TWO instances, upper and lower
 *      CldFlt0.etl                 the ETW trace file
 *    cng is used for hashing metadata, and the FSFilter HSM altitude is where a
 *    hierarchical-storage filter belongs: above the file system, below the
 *    encryption layer.
 * 4. The hydration path is the core behaviour: an intercepted read finds the
 *    block missing, asks the user-mode sync engine for it, waits, then lets the
 *    read continue - which is why a cloud file opens slowly the first time.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The placeholder metadata structure inside the reparse point.
 *  - The hydration request protocol (user mode to kernel).
 *  - The bitmap stream layout.
 *  - The division of labour between the upper and lower instances.
 *  - When dehydration releases local space.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_IO_PENDING
#define STATUS_IO_PENDING ((NTSTATUS)0x00000103L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define CF_POOL_TAG 0x66646c63u   /* 'cldf' */
#define CF_BLOCK_COUNT 512

/* Observed strings. */
static const WCHAR g_ReparseTagName[] =
    L":{3D0CE612-FDEE-43f7-8ACA-957BEC0CCBA0}.";
static const WCHAR g_BitmapStreamFormat[] =
    L":{3D0CE612-FDEE-43f7-8ACA-957BEC0CCBA0}.Bitmap.%d.%c%c";
static const WCHAR g_ReparseIndex[] = L"\\$Extend\\$Reparse:$R:$INDEX_ALLOCATION";
static const WCHAR g_DosDevices[] = L"\\DosDevices\\";
static const WCHAR g_InstanceLower[] = L"CldFlt";
static const WCHAR g_InstanceUpper[] = L"CldFltUpper";
static const WCHAR g_TraceFile[] = L"CldFlt0.etl";

/*
 * The Cloud Files reparse tag. The GUID in the string table is the authority; the
 * tag value here is the structure the reparse point carries.
 * GAP: the metadata fields inside the reparse buffer.
 */
typedef struct _CF_PLACEHOLDER {
    ULONG   ReparseTag;             /* the tag from the GUID above */
    ULONG   ReparseDataLength;
    ULONG   FileSize;
    ULONG   HydratedSize;
    ULONG   PinState;               /* always / never / inherited */
    ULONG   InSyncState;
    BOOLEAN Dehydrated;             /* content lives only in the cloud */
} CF_PLACEHOLDER, *PCF_PLACEHOLDER;

/* Which blocks of the file are present locally. */
typedef struct _CF_FILE {
    UNICODE_STRING  Name;
    RTL_BITMAP      HydrationBitmap;    /* the .Bitmap.%d stream */
    PULONG          BitmapBits;
    ULONG           BlockCount;
    ULONG           ReparseTag;
    BOOLEAN         IsPlaceholder;
    BOOLEAN         HydrationPending;
    KEVENT          HydrationEvent;
} CF_FILE, *PCF_FILE;

typedef struct _CF_STATE {
    PDRIVER_OBJECT  Self;
    PVOID           Filter;
    PVOID           LowerInstance;
    PVOID           UpperInstance;
    KSPIN_LOCK      Lock;
    CF_FILE         Files[16];
    ULONG           FileCount;
    UNICODE_STRING  DosDevices;
    BOOLEAN         HydrationInProgress;
    EX_RUNDOWN_REF  Rundown;
} CF_STATE, *PCF_STATE;

static CF_STATE g_Cf;

/* ------------------------------------------------------------------ */
/* Placeholder detection                                             */
/* ------------------------------------------------------------------ */

/*
 * A file is a placeholder iff it carries the Cloud Files reparse tag. Everything
 * else - hydration, dehydration, pinning - follows from that one fact.
 * GAP: reading the reparse buffer and the field checks that follow.
 */
static BOOLEAN
CfIsPlaceholder(_In_ const CF_PLACEHOLDER *Placeholder)
{
    if (Placeholder == NULL) {
        return FALSE;
    }
    /* GAP: compare Placeholder->ReparseTag against the tag built from
     * {3D0CE612-FDEE-43f7-8ACA-957BEC0CCBA0}. */
    return (Placeholder->Dehydrated || Placeholder->ReparseDataLength > 0) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* Hydration bitmap                                                  */
/* ------------------------------------------------------------------ */

/*
 * The bitmap records which blocks have been downloaded, so a read of an already
 * present block is not hydrated again.
 * GAP: the bitmap stream layout and the block size.
 */
static BOOLEAN
CfBlockPresent(_In_ PCF_FILE File, _In_ ULONG BlockIndex)
{
    if (BlockIndex >= File->BlockCount) {
        return FALSE;
    }
    return RtlTestBit(&File->HydrationBitmap, BlockIndex) ? TRUE : FALSE;
}

static VOID
CfMarkBlockPresent(_Inout_ PCF_FILE File, _In_ ULONG BlockIndex)
{
    KIRQL irql;

    if (BlockIndex >= File->BlockCount) {
        return;
    }
    KeAcquireSpinLock(&g_Cf.Lock, &irql);
    RtlSetBit(&File->HydrationBitmap, BlockIndex);
    KeReleaseSpinLock(&g_Cf.Lock, irql);
}

/* ------------------------------------------------------------------ */
/* Hydration                                                         */
/* ------------------------------------------------------------------ */

/*
 * The interception path: a read of a block that is not present is held while the
 * user-mode sync engine fetches it. This is why the first open of a cloud file
 * is slow and later ones are not.
 * GAP: the request protocol and how the wait is bounded.
 */
static NTSTATUS
CfHydrateBlock(_Inout_ PCF_STATE State, _Inout_ PCF_FILE File, _In_ ULONG BlockIndex,
               _In_ ULONG Flags)
{
    LARGE_INTEGER timeout;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Flags);

    if (CfBlockPresent(File, BlockIndex)) {
        return STATUS_SUCCESS;          /* already local */
    }

    File->HydrationPending = TRUE;
    State->HydrationInProgress = TRUE;

    /* GAP: tell the user-mode service which file/block is needed. */
    timeout.QuadPart = -((LONGLONG)30 * 10000000);    /* 30 s, provisional */
    status = KeWaitForSingleObject(&File->HydrationEvent, Executive, KernelMode,
                                   FALSE, &timeout);

    File->HydrationPending = FALSE;
    State->HydrationInProgress = FALSE;

    if (NT_SUCCESS(status)) {
        CfMarkBlockPresent(File, BlockIndex);
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Instances                                                         */
/* ------------------------------------------------------------------ */

/*
 * Two instances exist: CldFlt below and CldFltUpper above. The upper one sees the
 * file after other filters have had their say.
 * GAP: the division of labour between them.
 */
static NTSTATUS
CfAttachInstances(_Inout_ PCF_STATE State)
{
    /* The instance names are kept in static storage: the structures outlive this
     * call, so pointing at locals would dangle. */
    static UNICODE_STRING lowerName;
    static UNICODE_STRING upperName;

    RtlInitUnicodeString(&lowerName, (PWSTR)g_InstanceLower);
    RtlInitUnicodeString(&upperName, (PWSTR)g_InstanceUpper);

    State->LowerInstance = &lowerName;
    State->UpperInstance = &upperName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CfCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (stack->FileObject == NULL) {
        status = STATUS_UNSUCCESSFUL;
    } else {
        /* GAP: query the reparse point, and if it is a placeholder record the
         * file so hydration can be tracked. */
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
CfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG i;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Cf, sizeof(g_Cf));
    KeInitializeSpinLock(&g_Cf.Lock);
    ExInitializeRundownProtection(&g_Cf.Rundown);
    RtlInitUnicodeString(&g_Cf.DosDevices, (PWSTR)g_DosDevices);

    status = IoCreateDevice(DriverObject, sizeof(CF_STATE), NULL,
                            FILE_DEVICE_DISK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cf.Self = DriverObject;

    /* One tracked file, so the bitmap path is live. */
    for (i = 0; i < 1; i++) {
        PCF_FILE file = &g_Cf.Files[g_Cf.FileCount++];

        RtlZeroMemory(file, sizeof(*file));
        file->BitmapBits = (PULONG)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                   CF_BLOCK_COUNT / 8, CF_POOL_TAG);
        if (file->BitmapBits == NULL) {
            break;
        }
        RtlZeroMemory(file->BitmapBits, CF_BLOCK_COUNT / 8);
        RtlInitializeBitMap(&file->HydrationBitmap, file->BitmapBits, CF_BLOCK_COUNT);
        RtlClearAllBits(&file->HydrationBitmap);
        file->BlockCount = CF_BLOCK_COUNT;
        KeInitializeEvent(&file->HydrationEvent, NotificationEvent, FALSE);
    }

    (VOID)CfAttachInstances(&g_Cf);

    (VOID)&CfIsPlaceholder;
    (VOID)&CfHydrateBlock;
    (VOID)g_ReparseTagName;
    (VOID)g_BitmapStreamFormat;
    (VOID)g_ReparseIndex;
    (VOID)g_TraceFile;
    /* FltRegisterFilter and SeConvertStringSecurityDescriptorToSecurityDescriptor
     * are imported by the original but not declared in this header set, so they
     * are recorded rather than stubbed with invented signatures. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CfCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CfPassThrough;
    return STATUS_SUCCESS;
}
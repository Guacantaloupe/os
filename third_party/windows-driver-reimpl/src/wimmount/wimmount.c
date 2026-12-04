/*
 * wimmount.c — Clean-room C reimplementation of Microsoft's wimmount.sys
 *               ("Wim file system Driver", 87 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Wim file system Driver"; two DLLs - ntoskrnl and FLTMGR. The string table
 *    is dominated by the Rtl*Feature* family.
 * 2. WIM is the Windows Imaging Format, used for install.wim and boot.wim, and its defining property is
 *    SINGLE-INSTANCING: when the same file appears in several image indexes the data is stored once and
 *    each index only records that the file belongs to it. That is how one install.wim can hold ten
 *    Windows editions with the shared files stored a single time.
 * 3. wimmount lets one index of a WIM be mounted as a directory. Note that although the
 *    FileDescription says "file system", the FLTMGR import says it is a MINIFILTER, not an independent
 *    file system: it redirects the I/O under the mount point to the WIM's file data. That is the
 *    cleverest trick in this project so far - implementing a whole file system would mean cache
 *    coherency, directory locking, memory mapping and paging I/O, while a filter only has to intercept
 *    a path and redirect it. The price is dependence on a real file system underneath and a performance
 *    cost on the filter path.
 *    It also makes wimmount the fifth redirecting filter here, after bindflt, wcifs, luafv and
 *    filecrypt - and the first whose target is image content rather than another volume or a decrypted
 *    stream.
 * 4. The Rtl*Feature* set is Microsoft's feature-configuration and feature-usage framework, the same one
 *    intelppm uses (round 144): one half reads and subscribes to feature switches for gradual rollout,
 *    the other records usage to decide whether to promote them. Its presence here says WIM mounting
 *    behaviour is itself gated - new compression algorithms and new mount modes ship on a subset of
 *    machines first, because the image format is evolving (WIM to ESD, changing compression) while the
 *    old mechanisms must keep working.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The WIM internal structure parse.
 *  - The redirect path matching rules.
 *  - Copy-on-write implementation.
 *  - Single-instance lookup.
 *  - Which feature switches exist.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_MEDIA_WRITE_PROTECTED
#define STATUS_MEDIA_WRITE_PROTECTED ((NTSTATUS)0xC00000A2L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define WM_POOL_TAG 0x776d6977u   /* 'wimw' */
#define WM_MAX_INDEXES 4
#define WM_MAX_CHANGES 8

/* Observed: the feature configuration and usage family. */
static const WCHAR g_FeatureQuery[] = L"RtlQueryFeatureConfiguration";
static const WCHAR g_FeatureNotify[] = L"RtlRegisterFeatureConfigurationChangeNotification";
static const WCHAR g_FeatureStamp[] = L"RtlQueryFeatureConfigurationChangeStamp";
static const WCHAR g_UsageRegister[] = L"RtlRegisterFeatureUsageProvider";
static const WCHAR g_UsageRecord[] = L"RtlRecordFeatureUsage";
static const WCHAR g_UsageNotify[] = L"RtlNotifyFeatureUsage";

/* One image index in the WIM: its own file tree, sharing data with others. */
typedef struct _WM_INDEX {
    ULONG       IndexNumber;
    WCHAR       Name[32];
    ULONG64     UncompressedBytes;
    ULONG       FileCount;
    BOOLEAN     Mounted;
} WM_INDEX, *PWM_INDEX;

/* A write that landed in the change directory instead of the image. */
typedef struct _WM_CHANGE {
    ULONG       ChangeId;
    WCHAR       Path[64];
    ULONG64     Offset;
    ULONG       Length;
    BOOLEAN     Committed;
} WM_CHANGE, *PWM_CHANGE;

typedef struct _WM_MOUNT {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WM_INDEX        Indexes[WM_MAX_INDEXES];
    ULONG           IndexCount;
    ULONG           MountedIndex;
    WM_CHANGE       Changes[WM_MAX_CHANGES];
    ULONG           ChangeCount;
    ULONG           ReadsRedirected;
    ULONG           WritesRedirected;
    ULONG64         BytesServed;
    BOOLEAN         FeatureNewCompression;
    EX_RUNDOWN_REF  Rundown;
} WM_MOUNT, *PWM_MOUNT;

static WM_MOUNT g_Wm;

/* ------------------------------------------------------------------ */
/* Indexes                                                           */
/* ------------------------------------------------------------------ */

/*
 * The index's file tree shares data with the others through single-instancing, so mounting an index does
 * not copy anything - it just records which tree is visible.
 * GAP: the WIM header and resource table parse.
 */
static NTSTATUS
WmAddIndex(_Inout_ PWM_MOUNT State, _In_ ULONG IndexNumber, _In_ PCWSTR Name,
           _In_ ULONG64 UncompressedBytes, _In_ ULONG FileCount)
{
    KIRQL irql;
    PWM_INDEX index;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->IndexCount >= WM_MAX_INDEXES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    index = &State->Indexes[State->IndexCount++];
    RtlZeroMemory(index, sizeof(*index));
    index->IndexNumber = IndexNumber;
    for (i = 0; i < 31 && Name[i] != L'\0'; i++) {
        index->Name[i] = Name[i];
    }
    index->UncompressedBytes = UncompressedBytes;
    index->FileCount = FileCount;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Redirect                                                          */
/* ------------------------------------------------------------------ */

/*
 * A read under the mount point is served from the WIM: the path is looked up in the mounted index and
 * the data is decompressed on demand. A write does not go to the image at all - it lands in the change
 * directory, which is copy-on-write and is why a read-only image can be mounted read-write.
 * GAP: the path-to-resource lookup, the decompressor and the change directory plumbing.
 */
static NTSTATUS
WmRedirectIo(_Inout_ PWM_MOUNT State, _In_ PCWSTR Path, _In_ BOOLEAN Write,
             _In_ ULONG64 Offset, _In_ ULONG Length)
{
    PWM_INDEX index;
    KIRQL irql;

    if (Path == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    if (State->MountedIndex >= State->IndexCount) {
        return STATUS_UNSUCCESSFUL;     /* nothing mounted */
    }
    index = &State->Indexes[State->MountedIndex];

    if (!Write) {
        State->ReadsRedirected++;
        State->BytesServed += Length;
        (VOID)Offset;
        (VOID)index;
        return STATUS_SUCCESS;
    }

    /* A write becomes a change record; the image itself is never modified. */
    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ChangeCount >= WM_MAX_CHANGES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_MEDIA_WRITE_PROTECTED;    /* no room for another change: fail the write */
    }
    State->Changes[State->ChangeCount].ChangeId = State->ChangeCount + 1;
    State->Changes[State->ChangeCount].Offset = Offset;
    State->Changes[State->ChangeCount].Length = Length;
    State->ChangeCount++;
    State->WritesRedirected++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_FeatureNotify;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Feature gating                                                    */
/* ------------------------------------------------------------------ */

/*
 * The image format is evolving - WIM to ESD, compression changing - so new behaviour ships behind a
 * feature switch on a subset of machines, and usage is reported back to decide whether to promote it.
 * GAP: which features are read and what each changes.
 */
static VOID
WmLoadFeatureState(_Inout_ PWM_MOUNT State)
{
    State->FeatureNewCompression = FALSE;   /* off unless the switch says otherwise */

    (VOID)g_FeatureQuery;
    (VOID)g_FeatureStamp;
    (VOID)g_UsageRegister;
    (VOID)g_UsageRecord;
    (VOID)g_UsageNotify;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wm, sizeof(g_Wm));
    KeInitializeSpinLock(&g_Wm.Lock);
    ExInitializeRundownProtection(&g_Wm.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wm.Self = deviceObject;

    /* Two indexes sharing data, the first mounted, one read and one write redirected. */
    (VOID)WmAddIndex(&g_Wm, 1, L"Windows 11 Pro", 16ULL * 1024 * 1024 * 1024, 120000);
    (VOID)WmAddIndex(&g_Wm, 2, L"Windows 11 Home", 15ULL * 1024 * 1024 * 1024, 115000);
    g_Wm.MountedIndex = 0;
    g_Wm.Indexes[0].Mounted = TRUE;

    (VOID)WmRedirectIo(&g_Wm, L"\\Windows\\System32\\ntoskrnl.exe", FALSE, 0, 4096);
    (VOID)WmRedirectIo(&g_Wm, L"\\Windows\\System32\\test.txt", TRUE, 0, 512);
    WmLoadFeatureState(&g_Wm);

    /* The FLTMGR registration and the WIM library interface are GAPs: fltmgr.h and wimgapi.h are not in
     * this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WmPassThrough;
    return STATUS_SUCCESS;
}
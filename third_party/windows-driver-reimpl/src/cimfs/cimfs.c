/*
 * cimfs.c — Clean-room C reimplementation of Microsoft's cimfs.sys
 *            ("CimFS driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "CimFS driver"; no INF (inbox). Exactly ONE imported
 *    DLL - ntoskrnl, about 167 functions - with no storage-port, network or
 *    user-mode dependency. That is a self-contained file system.
 * 2. Mechanism:
 *      IoRegisterFileSystem plus IoAcquireVpbSpinLock/ReleaseVpbSpinLock and
 *          IoGetBaseFileSystemDeviceObject - it registers as a real file system
 *          and takes the volume parameter block lock like any other.
 *      CcCoherencyFlushAndPurgeCache / CcPurgeCacheSection /
 *          CcUninitializeCacheMap / CcWaitForCurrentLazyWriterActivity - the
 *          image stream is a cached file, flushed and purged on demand.
 *      ZwCreateSection + MmMapViewInSystemSpaceEx / MmUnmapViewInSystemSpace -
 *          the image is mapped into system space rather than copied.
 *      FsRtlGetFileExtents - the extents are read straight from the volume,
 *          which is how a layered image avoids a copy.
 *      IoCreateDeviceSecure with the SDDL from the string table,
 *          "D:P(A;;GA;;;SY)(A;;GA;;;BA)", plus
 *          SeConvertStringSecurityDescriptorToSecurityDescriptor and
 *          IoValidateDeviceIoControlAccess: the device is locked to SYSTEM and
 *          Administrators AND every IOCTL is validated again.
 *    Strings name the storage: $INDEX_ALLOCATION and :$DATA are NTFS stream names,
 *    so the image lives in named streams on the host volume, and
 *    "%wZ\%08x-%04x-..." is the image id in GUID text form. The ETW counters
 *    (NumFlushes, TotalEntriesFlushed, MaxEntriesStored, NumBucketLimitReached)
 *    describe a bounded bucket buffer that flushes when it fills.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The image metadata format (extent and index tables).
 *  - Layer merge semantics.
 *  - VPB mount/unmount sequencing.
 *  - The bucket capacity and flush policy.
 *  - The IOCTL set.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI NTSTATUS NTAPI IoRegisterFileSystem(_In_ PDEVICE_OBJECT DeviceObject);
NTKERNELAPI VOID NTAPI IoAcquireVpbSpinLock(_Out_ PKIRQL Irql);
NTKERNELAPI VOID NTAPI IoReleaseVpbSpinLock(_In_ KIRQL Irql);
NTKERNELAPI NTSTATUS NTAPI CcPurgeCacheSection(_In_ PVOID SectionObjectPointer,
                                               _In_opt_ PVOID FileOffset,
                                               _In_ ULONG Length,
                                               _In_ BOOLEAN UninitializeCacheMaps);
NTKERNELAPI PVOID NTAPI MmMapViewInSystemSpaceEx(_In_ PVOID Section,
                                                 _Out_ PVOID *MappedBase,
                                                 _Inout_ PSIZE_T ViewSize,
                                                 _In_ ULONG64 SectionOffset,
                                                 _In_ ULONG_PTR Flags);
NTKERNELAPI NTSTATUS NTAPI IoValidateDeviceIoControlAccess(_In_ PIRP Irp, _In_ ULONG RequiredAccess);

#define CI_POOL_TAG 0x666d6963u   /* 'cimf' */
#define CI_MAX_BUCKET_ENTRIES 64

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\cimfs";
static const WCHAR g_ControlName[] = L"\\Device\\cimfs\\control";
static const WCHAR g_LinkName[] = L"\\DosDevices\\CimfsControl";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
static const WCHAR g_ImageIdFormat[] = L"%wZ\\%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x";
static const WCHAR g_StreamIndex[] = L"$INDEX_ALLOCATION";
static const WCHAR g_StreamData[] = L":$DATA";
static const WCHAR g_MountMgr[] = L"\\Device\\MountPointManager";

/* The bucket buffer the ETW counters describe. */
typedef struct _CI_BUCKET {
    ULONG   Count;
    ULONG   Capacity;
    ULONG64 DroppedOnLimit;         /* NumBucketLimitReached */
    ULONG   FlushCount;             /* NumFlushes */
    ULONG   TotalFlushed;           /* TotalEntriesFlushed */
} CI_BUCKET, *PCI_BUCKET;

typedef struct _CI_IMAGE {
    GUID            ImageId;        /* %08x-%04x-... */
    PVOID           Section;        /* ZwCreateSection */
    PVOID           ViewBase;       /* MmMapViewInSystemSpaceEx */
    SIZE_T          ViewSize;
    ULONG           ExtentCount;    /* FsRtlGetFileExtents */
    BOOLEAN         Mapped;
    BOOLEAN         ReadOnly;
} CI_IMAGE, *PCI_IMAGE;

typedef struct _CI_STATE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  Control;
    KSPIN_LOCK      Lock;
    CI_IMAGE        Images[8];
    ULONG           ImageCount;
    CI_BUCKET       Bucket;
    EX_RUNDOWN_REF  Rundown;
} CI_STATE, *PCI_STATE;

static CI_STATE g_Ci;

/* ------------------------------------------------------------------ */
/* Bucket buffer                                                     */
/* ------------------------------------------------------------------ */

/*
 * Entries accumulate in a bounded bucket; when it fills it is flushed and the
 * limit hit is counted. That is what NumBucketLimitReached means.
 * GAP: the capacity and the flush policy.
 */
static NTSTATUS
CiBucketAdd(_Inout_ PCI_STATE State, _In_ ULONG EntrySize)
{
    KIRQL irql;
    NTSTATUS status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(EntrySize);

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->Bucket.Count >= State->Bucket.Capacity) {
        if (State->Bucket.Capacity >= CI_MAX_BUCKET_ENTRIES) {
            State->Bucket.DroppedOnLimit++;
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            /* Grow the bucket. */
            State->Bucket.Capacity *= 2;
            if (State->Bucket.Capacity > CI_MAX_BUCKET_ENTRIES) {
                State->Bucket.Capacity = CI_MAX_BUCKET_ENTRIES;
            }
        }
    }
    if (NT_SUCCESS(status)) {
        State->Bucket.Count++;
    }
    KeReleaseSpinLock(&State->Lock, irql);
    return status;
}

static VOID
CiBucketFlush(_Inout_ PCI_STATE State)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    State->Bucket.TotalFlushed += State->Bucket.Count;
    State->Bucket.Count = 0;
    State->Bucket.FlushCount++;
    KeReleaseSpinLock(&State->Lock, irql);
}

/* ------------------------------------------------------------------ */
/* Image mapping                                                     */
/* ------------------------------------------------------------------ */

/*
 * An image is a named stream on the host volume, mapped into system space. The
 * extents are read straight from the volume so no copy is needed.
 * GAP: the image metadata format and the layer merge.
 */
static NTSTATUS
CiMapImage(_Inout_ PCI_STATE State, _In_ const GUID *ImageId, _In_ SIZE_T Size)
{
    PCI_IMAGE image;
    KIRQL irql;
    NTSTATUS status;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ImageCount >= 8) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    image = &State->Images[State->ImageCount];
    RtlZeroMemory(image, sizeof(*image));
    image->ImageId = *ImageId;
    image->ViewSize = Size;
    image->ReadOnly = TRUE;
    State->ImageCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    /* GAP: ZwCreateSection on the named stream, then a system-space view. */
    status = STATUS_SUCCESS;

    (VOID)g_ImageIdFormat;
    (VOID)g_StreamIndex;
    (VOID)g_StreamData;
    return status;
}

static VOID
CiUnmapImage(_In_ PCI_IMAGE Image)
{
    if (Image->Mapped && Image->ViewBase != NULL) {
        MmUnmapViewInSystemSpace(Image->ViewBase);
        Image->ViewBase = NULL;
        Image->Mapped = FALSE;
    }
}

/* ------------------------------------------------------------------ */
/* Security                                                          */
/* ------------------------------------------------------------------ */

/*
 * Two layers: the device is created with the SDDL from the string table (SYSTEM
 * and Administrators only), and every IOCTL is validated again - IoNotRequired
 * style, because the device DACL alone is not enough for this surface.
 * GAP: the required access mask per IOCTL.
 */
static NTSTATUS
CiCheckIoctlAccess(_In_ PIRP Irp)
{
    NTSTATUS status = IoValidateDeviceIoControlAccess(Irp, FILE_READ_DATA | FILE_WRITE_DATA);

    if (!NT_SUCCESS(status)) {
        (VOID)g_Sddl;
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CiDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    UNREFERENCED_PARAMETER(DeviceObject);

    status = CiCheckIoctlAccess(Irp);
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    /* GAP: the CimFS IOCTL set (image create/open, layer merge). */
    UNREFERENCED_PARAMETER(stack);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
CiPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING link;
    GUID sampleId;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ci, sizeof(g_Ci));
    KeInitializeSpinLock(&g_Ci.Lock);
    ExInitializeRundownProtection(&g_Ci.Rundown);
    g_Ci.Bucket.Capacity = 16;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&link, (PWSTR)g_LinkName);

    status = IoCreateDevice(DriverObject, sizeof(CI_STATE), &name,
                            FILE_DEVICE_DISK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ci.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Ci;

    /* A real file system registers itself and takes the VPB lock like any other. */
    (VOID)IoRegisterFileSystem(deviceObject);
    {
        KIRQL irql;

        IoAcquireVpbSpinLock(&irql);
        IoReleaseVpbSpinLock(irql);
    }

    (VOID)IoCreateSymbolicLink(&link, &name);

    RtlZeroMemory(&sampleId, sizeof(sampleId));
    (VOID)CiMapImage(&g_Ci, &sampleId, 0);

    (VOID)CiBucketAdd(&g_Ci, 0);
    CiBucketFlush(&g_Ci);

    (VOID)&CiUnmapImage;
    (VOID)g_ControlName;
    (VOID)g_MountMgr;
    /* Central to the original but not declared here, so recorded rather than
     * stubbed with invented signatures:
     *   IoCreateDeviceSecure + SeConvertStringSecurityDescriptorToSecurityDescriptor
     *       - the device is created with the SDDL above (SYSTEM + Administrators
     *         only); this header set has no ACL types to build it by hand.
     *   FsRtlInsertExtraCreateParameter - the image descriptor travels as an ECP
     *       on the create request. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = CiDeviceControl;
    return STATUS_SUCCESS;
}
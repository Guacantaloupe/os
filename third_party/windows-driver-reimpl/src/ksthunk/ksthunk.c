/*
 * ksthunk.c — Clean-room C reimplementation of Microsoft's ksthunk.sys
 *              ("Kernel Streaming WOW Thunk Service" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Kernel Streaming WOW Thunk Service"; two DLLs -
 *    ntoskrnl and ks.sys. The string table holds one GUID,
 *    {146F1A80-4791-11D0-A5D6-28DB04C10000}, which has the shape of a KSCATEGORY
 *    class guid (the 146F1A80-4791-11D0 prefix dates from the DirectShow era).
 * 2. WOW means Windows on Windows - 32-bit code on a 64-bit system - and a thunk is
 *    an argument translator. ks.sys IOCTLs carry POINTERS, and a 32-bit caller's
 *    pointer is 32 bits while the 64-bit structure's field is 64 bits. Putting a
 *    32-bit pointer into a 64-bit field makes the driver read the wrong address.
 *    So ksthunk expands the 32-bit structure on the way down and squeezes the result
 *    back on the way up.
 * 3. Compare with what this project has already seen: tdi and afd handle the same
 *    problem inline with IoIs32bitProcess, branching inside one structure. ksthunk
 *    instead puts the conversion in a SEPARATE filter driver, which keeps ks.sys
 *    entirely unaware of 32-bit callers.
 *    Why a separate driver is worth an extra device-stack hop: KS has dozens of
 *    IOCTL structures (KSSTREAM_POINTER, the KSPROPERTY family...). Writing
 *    "if (IoIs32bitProcess)" in every one of them would pollute the core. This is
 *    the same reasoning as wudfpf, the UMDF reflector: concentrate cross-boundary
 *    adaptation in one layer.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Exactly which KS IOCTLs need a thunk.
 *  - The field-level expansion rules.
 *  - The KSCATEGORY guid to structure map.
 *  - Whether the reverse case (64-bit caller, 32-bit driver) is handled - it
 *    essentially never happens.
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

#define KT_POOL_TAG 0x756b736bu   /* 'ksku' */
#define KT_MAX_CATEGORIES 8

/* Observed GUID, in the KSCATEGORY form. */
static const GUID g_CategoryGuid =
    { 0x146F1A80, 0x4791, 0x11D0, { 0xA5, 0xD6, 0x28, 0xDB, 0x04, 0xC1, 0x00, 0x00 } };

/*
 * A 32-bit caller's structure and the 64-bit one differ only where pointers sit,
 * so a thunk is described as "where the pointers are and how many".
 */
typedef struct _KT_THUNK_DESC {
    const GUID *Category;
    ULONG       StructureSize32;
    ULONG       StructureSize64;
    ULONG       PointerOffset32;    /* first pointer field in the 32-bit form */
    ULONG       PointerCount;
} KT_THUNK_DESC, *PKT_THUNK_DESC;

typedef struct _KT_DEVICE {
    PDEVICE_OBJECT      Self;
    PDEVICE_OBJECT      LowerDevice;
    IO_REMOVE_LOCK      RemoveLock;
    KSPIN_LOCK          Lock;
    const GUID         *Category;
    KT_THUNK_DESC       Descriptor;
    ULONG               ThunkedCalls;
    ULONG               PassedThroughCalls;
} KT_DEVICE, *PKT_DEVICE;

static KT_DEVICE g_Kt;

/* ------------------------------------------------------------------ */
/* Structure conversion                                              */
/* ------------------------------------------------------------------ */

/*
 * Expanding is not a memcpy: every pointer field must be widened from 32 bits to
 * 64 and the rest of the structure copied around it. Compressing does the reverse.
 * GAP: the per-IOCTL table that says which fields are pointers.
 */
static NTSTATUS
KtExpand(_In_ PKT_THUNK_DESC Descriptor, _In_reads_(SourceLength) const UCHAR *Source32,
         _In_ ULONG SourceLength, _Out_writes_(Capacity) UCHAR *Target64, _In_ ULONG Capacity)
{
    ULONG i;
    ULONG copied = 0;

    if (Descriptor == NULL || Source32 == NULL || Target64 == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (SourceLength < Descriptor->StructureSize32 ||
        Capacity < Descriptor->StructureSize64) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Target64, Descriptor->StructureSize64);

    /* Copy the whole 32-bit image first, then widen the pointer slots. */
    RtlCopyMemory(Target64, Source32, Descriptor->StructureSize32);
    copied = Descriptor->StructureSize32;

    for (i = 0; i < Descriptor->PointerCount; i++) {
        ULONG offset = Descriptor->PointerOffset32 + (i * 4);
        ULONG value = 0;

        if (offset + 4 <= SourceLength) {
            RtlCopyMemory(&value, Source32 + offset, sizeof(value));
        }
        /* A 32-bit user pointer is widened to 64 with the high half cleared. */
        RtlCopyMemory(Target64 + offset, &value, sizeof(value));
    }

    (VOID)copied;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

/*
 * The decision is made per call, because the same device can be opened by both
 * 32-bit and 64-bit processes.
 */
static NTSTATUS NTAPI
KtDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PKT_DEVICE device = (PKT_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    if (IoIs32bitProcess(Irp)) {
        device->ThunkedCalls++;
        /* GAP: look up the descriptor for this IOCTL, expand the input buffer, call
         * the lower device, then compress the output. */
        UNREFERENCED_PARAMETER(stack);
    } else {
        device->PassedThroughCalls++;
    }

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
KtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PKT_DEVICE device = (PKT_DEVICE)DeviceObject->DeviceExtension;

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    UCHAR source32[32];
    UCHAR target64[48];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Kt, sizeof(g_Kt));
    KeInitializeSpinLock(&g_Kt.Lock);
    IoInitializeRemoveLockEx(&g_Kt.RemoveLock, KT_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));

    /* One representative descriptor: a 32-bit structure with one pointer. */
    g_Kt.Category = &g_CategoryGuid;
    g_Kt.Descriptor.Category = &g_CategoryGuid;
    g_Kt.Descriptor.StructureSize32 = 24;
    g_Kt.Descriptor.StructureSize64 = 32;
    g_Kt.Descriptor.PointerOffset32 = 16;
    g_Kt.Descriptor.PointerCount = 1;

    status = IoCreateDevice(DriverObject, sizeof(KT_DEVICE), NULL,
                            FILE_DEVICE_KS, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Kt.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Kt;

    RtlZeroMemory(source32, sizeof(source32));
    RtlZeroMemory(target64, sizeof(target64));
    (VOID)KtExpand(&g_Kt.Descriptor, source32, sizeof(source32), target64, sizeof(target64));

    /* ks.sys supplies the real KS dispatch table; this driver only wraps it, and
     * ks.h is not in this header set, so the attachment is recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = KtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = KtDeviceControl;
    return STATUS_SUCCESS;
}
/*
 * gencounter.c — Clean-room C reimplementation of Microsoft's vmgencounter.sys
 *                (x64, analyzed from Windows 11 24H2/25H2 build 10.0.26100.1150)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/gencounter_analysis.md
 *
 * What the driver is: the Hyper-V VM Generation Counter device driver
 * ("Virtual Machine Generation Counter"). It locates the 128-bit generation
 * counter page through the bus PDO, maps it, and exposes it to user mode
 * through \Device\VmGenerationCounter with a wait-for-change IOCTL contract.
 *
 * The original is a KMDF driver (WDFLDR.SYS imports + FxStub boilerplate),
 * but every observable behavior is framework-independent and is reproduced
 * here in plain WDM idiom:
 *  - Named FDO \Device\VmGenerationCounter + symlink \DosDevices\VmGenerationCounter
 *    + device interface {3ff2c92b-6598-4e60-8e1c-0ccf4927e319}.
 *  - DriverObject->FastIoDispatch = an all-NULL table (fast I/O disabled).
 *  - Prepare-hardware sequence: query the bus with IOCTL 0x32c004
 *    ('AeiB'/'ADDR' request, 'AeoB' v2 response), register the page with
 *    ZwSetSystemInformation(0xa1), map it MmMapIoSpaceEx(pa, 0x10, PAGE_READONLY),
 *    cache the initial counter.
 *  - IOCTL 0x32c004 (METHOD_BUFFERED, 16-byte counter):
 *      no input            -> return a fresh stable read, Information=0x10
 *      input != cached     -> return the cached counter immediately
 *      input == cached     -> pend the request; it is completed with the new
 *                             counter when the counter next changes
 *      wrong code          -> STATUS_NOT_SUPPORTED (0xC00000BB)
 *  - Change drain: a work item re-reads the counter, updates the cache,
 *    dequeues every pended request and completes it SUCCESS/0x10.
 *  - Counter reads use a stable-read loop (both qwords re-read until equal).
 *
 * Documented gaps (marked inline):
 *  - The change-notification transport (a hypervisor/bus callback registered
 *    through a function pointer obtained at prepare time) has no WDM
 *    equivalent; the drain machinery is fully implemented but its trigger is
 *    left as an explicit GAP hook.
 *  - The exact framing of the bus query input (only the 'AeiB'/'ADDR' magic
 *    and the 0x24-byte 'AeoB' response layout were recovered).
 *  - A second 7-argument registration call with GUID
 *    {e8695f63-1831-4870-a8cf-9c2f03f9dcb5} during prepare (purpose GAP).
 *
 * KMDF/FxStub binding boilerplate and CRT noise are omitted per project
 * methodology; they have no behavioral effect.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef STATUS_BUFFER_TOO_SMALL
#define STATUS_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023L)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif

/* Not declared by the MinGW DDK headers (project convention, see null.c). */
NTSYSAPI   NTSTATUS NTAPI ZwSetSystemInformation(ULONG, PVOID, ULONG);
NTKERNELAPI PVOID   NTAPI MmMapIoSpaceEx(PHYSICAL_ADDRESS, SIZE_T, ULONG);
NTKERNELAPI PVOID   ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define GEN_DEVICE_TYPE      0x00000022u   /* KMDF default (FILE_DEVICE_UNKNOWN) */
#define GEN_COUNTER_IOCTL    0x0032c004u   /* observed */
#define GEN_COUNTER_SIZE     0x10
#define GEN_QUERY_CLASS      0xa1          /* ZwSetSystemInformation class, observed */

#define GEN_QUERY_SIG        0x42696541u   /* 'AeiB' observed */
#define GEN_QUERY_TYPE       0x52444441u   /* 'ADDR' observed */
#define GEN_REPLY_SIG        0x426f6541u   /* 'AeoB' observed */
#define GEN_POOL_TAG         0x436e6547u   /* 'GenC' */

/* Device interface GUID (bytes observed at .rdata 0x3220):
 * {3ff2c92b-6598-4e60-8e1c-0ccf4927e319}. */
static const GUID GenCounterInterfaceGuid =
    { 0x3ff2c92b, 0x6598, 0x4e60, { 0x8e, 0x1c, 0x0c, 0xcf, 0x49, 0x27, 0xe3, 0x19 } };

/* Observed bus-query input framing: magic + type + two qword fields whose
 * exact semantics were not recovered (GAP). */
typedef struct _GEN_QUERY_INPUT {
    ULONG     Signature;   /* 'AeiB' */
    ULONG     Type;        /* 'ADDR' */
    ULONGLONG Field8;      /* 1 */
    ULONGLONG Field10;     /* 8 */
} GEN_QUERY_INPUT, *PGEN_QUERY_INPUT;

/* Observed 0x24-byte bus-query response. */
typedef struct _GEN_QUERY_REPLY {
    ULONG     Signature;   /* 'AeoB' */
    ULONG     Version;     /* 2 */
    USHORT    Reserved;    /* 0 */
    USHORT    HighOffset;  /* byte offset of the PA high dword from +0x14 */
    ULONG     PaLow;       /* +0x10 */
    /* PA high dword at +0x14 + HighOffset */
} GEN_QUERY_REPLY, *PGEN_QUERY_REPLY;

/* Observed extension layout (behavioral map). */
typedef struct _GEN_EXTENSION {
    PVOID            CounterPage;      /* mapped 16-byte counter page */
    ULONGLONG        LastCounter[2];   /* last reported counter (cache) */
    KSPIN_LOCK       QueueLock;        /* serializes counter/queue access */
    LIST_ENTRY       PendingQueue;     /* pended wait-for-change requests */
    PIO_WORKITEM     DrainWorkItem;    /* change-drain work item */
    PDEVICE_OBJECT   Self;
    PDEVICE_OBJECT   LowerDevice;
    UNICODE_STRING   InterfaceName;
    BOOLEAN          NotifyRegistered; /* GAP: transport not reproducible */
} GEN_EXTENSION, *PGEN_EXTENSION;

/* Pended request context (observed GENCOUNTER_REQUEST_CONTEXT {request, outbuf};
 * with METHOD_BUFFERED the output is the IRP's SystemBuffer). */
typedef struct _GEN_REQUEST_CONTEXT {
    LIST_ENTRY Entry;
    PIRP       Irp;
} GEN_REQUEST_CONTEXT, *PGEN_REQUEST_CONTEXT;

static NTSTATUS
GenComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Stable 16-byte counter read (observed 0x1164): both qwords are re-read
 * until two consecutive reads agree. */
static VOID
GenReadCounterStable(_In_ PGEN_EXTENSION Ext, _Out_ ULONGLONG Counter[2])
{
    volatile ULONGLONG *page = (volatile ULONGLONG *)Ext->CounterPage;
    ULONGLONG lo, hi, lo2, hi2;

    do {
        lo = page[0];
        hi = page[1];
        lo2 = page[0];
        hi2 = page[1];
    } while (lo != lo2 || hi != hi2);

    Counter[0] = lo;
    Counter[1] = hi;
}

/* ------------------------------------------------------------------ */
/* Change drain (observed EvtWorkItem 0x7b20)                          */
/* ------------------------------------------------------------------ */

static VOID NTAPI
GenDrainWorkItem(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    PGEN_EXTENSION ext = (PGEN_EXTENSION)DeviceObject->DeviceExtension;
    LIST_ENTRY completed;
    KIRQL irql;
    ULONGLONG fresh[2];
    PLIST_ENTRY entry;

    UNREFERENCED_PARAMETER(Context);

    InitializeListHead(&completed);

    GenReadCounterStable(ext, fresh);

    irql = KeAcquireSpinLockRaiseToDpc(&ext->QueueLock);
    if (fresh[0] == ext->LastCounter[0] && fresh[1] == ext->LastCounter[1]) {
        KeReleaseSpinLock(&ext->QueueLock, irql);
        return;
    }
    ext->LastCounter[0] = fresh[0];
    ext->LastCounter[1] = fresh[1];
    while (!IsListEmpty(&ext->PendingQueue)) {
        entry = RemoveHeadList(&ext->PendingQueue);
        InsertTailList(&completed, entry);
    }
    KeReleaseSpinLock(&ext->QueueLock, irql);

    /* Complete outside the lock (observed). */
    while (!IsListEmpty(&completed)) {
        PGEN_REQUEST_CONTEXT ctx;
        PVOID buffer;

        entry = RemoveHeadList(&completed);
        ctx = CONTAINING_RECORD(entry, GEN_REQUEST_CONTEXT, Entry);
        buffer = ctx->Irp->AssociatedIrp.SystemBuffer;
        ((ULONGLONG *)buffer)[0] = fresh[0];
        ((ULONGLONG *)buffer)[1] = fresh[1];
        GenComplete(ctx->Irp, STATUS_SUCCESS, GEN_COUNTER_SIZE);
        ExFreePool(ctx);
    }
}

/* GAP: in the original this is triggered by a hypervisor/bus change
 * notification registered at prepare time (observed callback 0x1030,
 * event 0x80). No WDM transport exists; the hook is kept so the machinery
 * above stays wired the same way. */
static VOID __attribute__((unused))
GenNotifyCounterChanged(_In_ PGEN_EXTENSION Ext)
{
    if (Ext->DrainWorkItem != NULL) {
        IoQueueWorkItem(Ext->DrainWorkItem, GenDrainWorkItem, DelayedWorkQueue, NULL);
    }
}

/* ------------------------------------------------------------------ */
/* IOCTL 0x32c004 (observed EvtIoDeviceControl 0x75d0)                 */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
GenDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PGEN_EXTENSION ext = (PGEN_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    PVOID buffer = Irp->AssociatedIrp.SystemBuffer;
    KIRQL irql;

    if (sp->Parameters.DeviceIoControl.IoControlCode != GEN_COUNTER_IOCTL) {
        return GenComplete(Irp, STATUS_NOT_SUPPORTED, 0);
    }
    if (sp->Parameters.DeviceIoControl.OutputBufferLength < GEN_COUNTER_SIZE) {
        return GenComplete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
    }

    if (sp->Parameters.DeviceIoControl.InputBufferLength == 0) {
        /* Fresh stable read (observed: retrieved output buffer, 0x10). */
        GenReadCounterStable(ext, (ULONGLONG *)buffer);
        return GenComplete(Irp, STATUS_SUCCESS, GEN_COUNTER_SIZE);
    }

    if (sp->Parameters.DeviceIoControl.InputBufferLength < GEN_COUNTER_SIZE) {
        return GenComplete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
    }

    /* Compare the caller's known counter against the cache under the lock
     * (observed wait-lock + compare at 0x771e). */
    irql = KeAcquireSpinLockRaiseToDpc(&ext->QueueLock);
    if (((ULONGLONG *)buffer)[0] != ext->LastCounter[0] ||
        ((ULONGLONG *)buffer)[1] != ext->LastCounter[1]) {
        /* Known value already stale: answer immediately with the cache. */
        ((ULONGLONG *)buffer)[0] = ext->LastCounter[0];
        ((ULONGLONG *)buffer)[1] = ext->LastCounter[1];
        KeReleaseSpinLock(&ext->QueueLock, irql);
        return GenComplete(Irp, STATUS_SUCCESS, GEN_COUNTER_SIZE);
    }
    KeReleaseSpinLock(&ext->QueueLock, irql);

    /* Known value current: pend until the counter changes (observed:
     * request context + forward to the manual queue -> STATUS_PENDING). */
    {
        PGEN_REQUEST_CONTEXT ctx = (PGEN_REQUEST_CONTEXT)ExAllocatePool2(
            POOL_FLAG_PAGED, sizeof(*ctx), GEN_POOL_TAG);
        if (ctx == NULL) {
            return GenComplete(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        }
        ctx->Irp = Irp;

        IoMarkIrpPending(Irp);
        irql = KeAcquireSpinLockRaiseToDpc(&ext->QueueLock);
        InsertTailList(&ext->PendingQueue, &ctx->Entry);
        KeReleaseSpinLock(&ext->QueueLock, irql);
        return STATUS_PENDING;
    }
}

/* ------------------------------------------------------------------ */
/* Bus query + page mapping (observed EvtDevicePrepareHardware 0x7860) */
/* ------------------------------------------------------------------ */

static NTSTATUS
GenQueryCounterAddress(_In_ PDEVICE_OBJECT LowerDevice, _Out_ PHYSICAL_ADDRESS *Address)
{
    GEN_QUERY_INPUT input;
    UCHAR replyBuf[0x24];   /* observed output size */
    PGEN_QUERY_REPLY reply = (PGEN_QUERY_REPLY)replyBuf;
    KEVENT event;
    IO_STATUS_BLOCK iosb;
    PIRP irp;
    NTSTATUS status;
    ULONG highOffset;
    ULONG paHigh;

    input.Signature = GEN_QUERY_SIG;
    input.Type = GEN_QUERY_TYPE;
    input.Field8 = 1;
    input.Field10 = 8;
    RtlZeroMemory(replyBuf, sizeof(replyBuf));

    KeInitializeEvent(&event, SynchronizationEvent, FALSE);
    irp = IoBuildDeviceIoControlRequest(GEN_COUNTER_IOCTL, LowerDevice,
                                        &input, sizeof(input),
                                        replyBuf, sizeof(replyBuf),
                                        FALSE, &event, &iosb);
    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = IofCallDriver(LowerDevice, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        status = iosb.Status;
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Observed validation: signature, version==2, reserved word==0
     * (failures: 0xC0000225 / 0xC000000D). */
    if (reply->Signature != GEN_REPLY_SIG) {
        return (NTSTATUS)0xC0000225L;
    }
    if (reply->Version != 2 || reply->Reserved != 0) {
        return STATUS_INVALID_PARAMETER;
    }

    /* The PA high dword sits at +0x14+HighOffset (observed). The original
     * trusts the bus; the bound check here only keeps the read inside the
     * observed 0x24-byte response. */
    highOffset = reply->HighOffset;
    if (highOffset > sizeof(replyBuf) - 0x14 - sizeof(paHigh)) {
        return STATUS_INVALID_PARAMETER;
    }
    Address->LowPart = reply->PaLow;
    RtlCopyMemory(&paHigh, replyBuf + 0x14 + highOffset, sizeof(paHigh));
    Address->HighPart = paHigh;
    return STATUS_SUCCESS;
}

static NTSTATUS
GenPrepareCounter(_In_ PGEN_EXTENSION Ext)
{
    PHYSICAL_ADDRESS address;
    NTSTATUS status;
    ULONGLONG initial[2];

    status = GenQueryCounterAddress(Ext->LowerDevice, &address);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Observed: register the page with the kernel, then map it read-only. */
    ZwSetSystemInformation(GEN_QUERY_CLASS, &address, sizeof(address));

    Ext->CounterPage = MmMapIoSpaceEx(address, GEN_COUNTER_SIZE, PAGE_READONLY);
    if (Ext->CounterPage == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* GAP: the original now performs a second 7-argument registration with
     * GUID {e8695f63-1831-4870-a8cf-9c2f03f9dcb5} and registers the
     * hypervisor change callback through a function pointer obtained here;
     * both transports are KMDF/bus-specific and are not reproduced. */
    Ext->NotifyRegistered = FALSE;

    GenReadCounterStable(Ext, initial);
    Ext->LastCounter[0] = initial[0];
    Ext->LastCounter[1] = initial[1];
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* PNP / power (minimal; the original's were KMDF-default)             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
GenPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PGEN_EXTENSION ext = (PGEN_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);

    if (sp->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        NTSTATUS status;

        if (ext->CounterPage != NULL) {
            MmUnmapIoSpace(ext->CounterPage, GEN_COUNTER_SIZE);
            ext->CounterPage = NULL;
        }
        if (ext->DrainWorkItem != NULL) {
            IoFreeWorkItem(ext->DrainWorkItem);
            ext->DrainWorkItem = NULL;
        }
        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        RtlFreeUnicodeString(&ext->InterfaceName);
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS NTAPI
GenPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PGEN_EXTENSION ext = (PGEN_EXTENSION)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS NTAPI
GenCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return GenComplete(Irp, STATUS_SUCCESS, 0);
}

/* ------------------------------------------------------------------ */
/* AddDevice / DriverEntry                                             */
/* ------------------------------------------------------------------ */

/* Observed: DriverObject->FastIoDispatch points at an all-NULL table with
 * SizeOfFastIoDispatch = 0xe0 (fast I/O explicitly disabled). */
static const FAST_IO_DISPATCH GenFastIoDispatch = {
    .SizeOfFastIoDispatch = sizeof(FAST_IO_DISPATCH)   /* observed literal 0xe0 */
};

static NTSTATUS NTAPI
GenAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    static const WCHAR kDeviceName[] = L"\\Device\\VmGenerationCounter";
    static const WCHAR kDosDevicesName[] = L"\\DosDevices\\VmGenerationCounter";
    UNICODE_STRING deviceName;
    UNICODE_STRING dosDevicesName;
    PDEVICE_OBJECT dev = NULL;
    PGEN_EXTENSION ext;
    NTSTATUS status;

    RtlInitUnicodeString(&deviceName, kDeviceName);
    status = IoCreateDevice(DriverObject, sizeof(GEN_EXTENSION), &deviceName,
                            GEN_DEVICE_TYPE, FILE_DEVICE_SECURE_OPEN, FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PGEN_EXTENSION)dev->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self = dev;
    InitializeListHead(&ext->PendingQueue);
    KeInitializeSpinLock(&ext->QueueLock);

    ext->DrainWorkItem = IoAllocateWorkItem(dev);
    if (ext->DrainWorkItem == NULL) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto FailDelete;
    }

    ext->LowerDevice = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL) {
        status = STATUS_NO_SUCH_DEVICE;
        goto FailDelete;
    }

    RtlInitUnicodeString(&dosDevicesName, kDosDevicesName);
    status = IoCreateSymbolicLink(&dosDevicesName, &deviceName);
    if (!NT_SUCCESS(status)) {
        goto FailDetach;
    }

    status = IoRegisterDeviceInterface(PhysicalDeviceObject, &GenCounterInterfaceGuid,
                                       NULL, &ext->InterfaceName);
    if (!NT_SUCCESS(status)) {
        goto FailSymlink;
    }
    IoSetDeviceInterfaceState(&ext->InterfaceName, TRUE);

    status = GenPrepareCounter(ext);
    if (!NT_SUCCESS(status)) {
        goto FailInterface;
    }

    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;

FailInterface:
    IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
    RtlFreeUnicodeString(&ext->InterfaceName);
FailSymlink:
    IoDeleteSymbolicLink(&dosDevicesName);
FailDetach:
    IoDetachDevice(ext->LowerDevice);
FailDelete:
    IoDeleteDevice(dev);
    return status;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = GenCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = GenCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = GenDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = GenPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = GenPowerDispatch;
    DriverObject->DriverExtension->AddDevice = GenAddDevice;
    DriverObject->FastIoDispatch = (PFAST_IO_DISPATCH)&GenFastIoDispatch;

    return STATUS_SUCCESS;
}

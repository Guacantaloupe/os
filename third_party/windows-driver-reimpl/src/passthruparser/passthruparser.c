/*
 * passthruparser.c — Clean-room C reimplementation of Microsoft's
 *                    passthruparser.sys ("Pass thru parser" 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Pass thru parser"; the string table is empty apart
 *    from version and ETW data, so the imports carry the design.
 * 2. Mechanism:
 *      IoAllocateMdl + MmBuildMdlForNonPagedPool
 *          - a pass-through layer has to describe the caller's non-paged buffer
 *            as an MDL before handing it to the driver below.
 *      IoFreeIrp (with IoAllocateIrp further down the import list)
 *          - it builds its own IRP rather than cloning the caller's.
 *      ExAcquirePushLockExclusiveEx
 *          - the parse context is updated exclusively here while queries use
 *            the shared form; that asymmetry is why a push lock, not a mutex.
 *      KeInitializeSpinLock
 *          - a short critical section inside the parse path.
 *      ObfDereferenceObject
 *          - the reference taken on the lower device is released.
 * Evidence: ../../analysis/passthruparser_analysis.md
 *
 * Documented gaps (marked inline):
 *  - The request/command structure that is parsed.
 *  - The context structure behind the push lock.
 *  - The MDL lifetime (per request vs cached).
 *  - Which lower driver it cooperates with.
 *  - The ETW events and the WMI class.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Push locks: the DDK headers expose neither the type nor the Ex variants. */
typedef ULONG_PTR EX_PUSH_LOCK;
NTKERNELAPI VOID NTAPI ExAcquirePushLockExclusiveEx(EX_PUSH_LOCK *PushLock, ULONG Flags);
NTKERNELAPI VOID NTAPI ExReleasePushLockExclusiveEx(EX_PUSH_LOCK *PushLock, ULONG Flags);

#define PP_POOL_TAG 0x72507350u   /* 'PsPr' */

typedef struct _PP_CONTEXT {
    EX_PUSH_LOCK    Lock;               /* exclusive for updates */
    KSPIN_LOCK      StateLock;
    PDEVICE_OBJECT  LowerDevice;
    ULONG           RequestCount;       /* parse statistics */
    ULONG           ByteCount;
} PP_CONTEXT, *PPP_CONTEXT;

static PP_CONTEXT g_Pp;

/* ------------------------------------------------------------------ */
/* MDL description of the caller's buffer                             */
/* ------------------------------------------------------------------ */

/*
 * Build an MDL over a non-paged buffer so the request can be forwarded with the
 * caller's own memory. This is the import pair that defines a pass-through
 * layer: IoAllocateMdl + MmBuildMdlForNonPagedPool.
 */
static PMDL
PpBuildBufferMdl(_In_ PVOID Buffer, _In_ ULONG Length)
{
    PMDL mdl;

    if (Buffer == NULL || Length == 0) {
        return NULL;
    }
    mdl = IoAllocateMdl(Buffer, Length, FALSE, FALSE, NULL);
    if (mdl == NULL) {
        return NULL;
    }
    MmBuildMdlForNonPagedPool(mdl);
    return mdl;
}

static VOID
PpFreeBufferMdl(_In_ PMDL Mdl)
{
    if (Mdl != NULL) {
        IoFreeMdl(Mdl);
    }
}

/* ------------------------------------------------------------------ */
/* Parse / forward                                                    */
/* ------------------------------------------------------------------ */

/*
 * Inspect the request without changing its meaning, then forward it.
 * GAP: the parsed structure and the forwarding target.
 */
static NTSTATUS
PpParseAndForward(_Inout_ PPP_CONTEXT Context, _In_ PVOID Buffer, _In_ ULONG Length)
{
    PMDL mdl;
    NTSTATUS status = STATUS_SUCCESS;

    mdl = PpBuildBufferMdl(Buffer, Length);
    if (mdl == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Update the shared statistics under the exclusive form of the push lock -
     * this is the asymmetry the import implies (readers take it shared). */
    ExAcquirePushLockExclusiveEx(&Context->Lock, 0);
    Context->RequestCount++;
    Context->ByteCount += Length;
    ExReleasePushLockExclusiveEx(&Context->Lock, 0);

    /* GAP: build the downstream IRP and send it; only the buffer
     * description is reproduced here. */
    (VOID)Context->LowerDevice;

    PpFreeBufferMdl(mdl);
    return status;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PpDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PPP_CONTEXT context = (PPP_CONTEXT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    status = PpParseAndForward(context,
                               Irp->AssociatedIrp.SystemBuffer,
                               stack->Parameters.DeviceIoControl.InputBufferLength);

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
PpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PPP_CONTEXT context = (PPP_CONTEXT)DeviceObject->DeviceExtension;

    if (context->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(context->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PpAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PPP_CONTEXT context;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(PP_CONTEXT), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    context = (PPP_CONTEXT)deviceObject->DeviceExtension;
    RtlZeroMemory(context, sizeof(*context));
    KeInitializeSpinLock(&context->StateLock);

    context->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (context->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pp, sizeof(g_Pp));

    DriverObject->DriverExtension->AddDevice = PpAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = PpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PpDeviceControl;
    return STATUS_SUCCESS;
}
/*
 * vmbusproxy.c — Clean-room C reimplementation of Microsoft's vmbusproxy.sys
 *                ("Microsoft Hyper-V VMBus Proxy Driver" 10.0.26100.4066)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Hyper-V VMBus Proxy Driver"; no companion
 *    INF, so the class is unavailable. The string table names the device, the
 *    descriptor and the policy values: \Device\vmbusproxy,
 *    D:P(A;;GA;;;SY)(A;;GA;;;BA), \...\Control\Class, NoDisplayClass,
 *    NoUseClass, DeviceCharacteristics, Exclusive, offer.
 * 2. Mechanism:
 *      RtlCreateSecurityDescriptor + RtlAddAccessAllowedAce + RtlLengthSid +
 *      RtlAbsoluteToSelfRelativeSD + RtlSetDaclSecurityDescriptor, then
 *      ObOpenObjectByPointer + ZwSetSecurityObject
 *          - CREATE FIRST, PATCH THE DACL AFTERWARDS. Same shape as mshwnclx.
 *          IoCreateDeviceSecure appears only as a string resolved through
 *          MmGetSystemRoutineAddress, not in the import table.
 *      ExCreateDpcEvent / ExQueueDpcEventWait / ExCancelDpcEventWait /
 *      ExDeleteDpcEvent
 *          - waiting at DPC level through a DPC event object. First driver in
 *            this project to use that primitive.
 *      push locks (exclusive and shared), rundown protection - a proxy table
 *          with many readers and rare updates.
 *      IoBuildPartialMdl + MmProbeAndLockSelectedPages - the MDL covers a page
 *          RANGE, not a whole buffer.
 *    Reading: the driver sits between the VMBus "offer" and device
 *    installation and enforces the class policy from \Control\Class, which is
 *    what NoDisplayClass / NoUseClass are for.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The offer message format and the proxy decision table.
 *  - The exact meaning of NoDisplayClass / NoUseClass values.
 *  - The DPC event's wait object and timeout.
 *  - Where the locked page range comes from.
 *  - The IoIsWdmVersionAvailable branch.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI NTSTATUS NTAPI ExCreateDpcEvent(_In_ ULONG Flags, _Out_ PVOID *DpcEvent);
NTKERNELAPI NTSTATUS NTAPI ExQueueDpcEventWait(_In_ PVOID DpcEvent, _In_ PVOID WaitBlock);
NTKERNELAPI NTSTATUS NTAPI ExCancelDpcEventWait(_In_ PVOID DpcEvent, _In_ PVOID WaitBlock);
NTKERNELAPI VOID NTAPI ExDeleteDpcEvent(_In_ PVOID DpcEvent);

/* Push locks: the DDK headers expose neither the type nor the Ex variants. */
typedef ULONG_PTR EX_PUSH_LOCK;
NTKERNELAPI VOID NTAPI ExAcquirePushLockSharedEx(EX_PUSH_LOCK *PushLock, ULONG Flags);
NTKERNELAPI VOID NTAPI ExReleasePushLockSharedEx(EX_PUSH_LOCK *PushLock, ULONG Flags);
NTKERNELAPI VOID NTAPI ExAcquirePushLockExclusiveEx(EX_PUSH_LOCK *PushLock, ULONG Flags);
NTKERNELAPI VOID NTAPI ExReleasePushLockExclusiveEx(EX_PUSH_LOCK *PushLock, ULONG Flags);

#define VP_POOL_TAG 0x50767056u   /* 'VpVP' */
#define VP_MAX_OFFERS 16

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\vmbusproxy";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
static const WCHAR g_ClassKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Class";
static const WCHAR g_ValueNoDisplayClass[] = L"NoDisplayClass";
static const WCHAR g_ValueNoUseClass[] = L"NoUseClass";

typedef struct _VP_OFFER {
    GUID        InstanceGuid;
    ULONG       ClassId;
    BOOLEAN     Allowed;
    BOOLEAN     Offered;
} VP_OFFER, *PVP_OFFER;

typedef struct _VP_STATE {
    PDEVICE_OBJECT  Self;
    EX_PUSH_LOCK    TableLock;          /* shared for lookups, exclusive writes */
    EX_RUNDOWN_REF  Rundown;
    PVOID           DpcEvent;           /* ExCreateDpcEvent */
    VP_OFFER        Offers[VP_MAX_OFFERS];
    ULONG           OfferCount;
    BOOLEAN         NoDisplayClass;
    BOOLEAN         NoUseClass;
} VP_STATE, *PVP_STATE;

static VP_STATE g_Vp;

/* ------------------------------------------------------------------ */
/* Policy                                                             */
/* ------------------------------------------------------------------ */

/*
 * The class policy decides whether an offered device may be installed.
 * GAP: the exact values of NoDisplayClass / NoUseClass and how they map to
 * device classes.
 */
static BOOLEAN
VpIsOfferAllowed(_Inout_ PVP_STATE State, _In_ ULONG ClassId)
{
    BOOLEAN allowed = TRUE;

    VP_STATE *state = State;

    ExAcquirePushLockSharedEx(&state->TableLock, 0);
    /* Display class is 4 in the setup class list; GAP: the real class mapping. */
    if (state->NoDisplayClass && ClassId == 4) {
        allowed = FALSE;
    }
    if (state->NoUseClass) {
        allowed = FALSE;
    }
    ExReleasePushLockSharedEx(&state->TableLock, 0);
    return allowed;
}

static VOID
VpRecordOffer(_Inout_ PVP_STATE State, _In_ const GUID *InstanceGuid, _In_ ULONG ClassId,
              _In_ BOOLEAN Allowed)
{
    ExAcquirePushLockExclusiveEx(&State->TableLock, 0);
    if (State->OfferCount < VP_MAX_OFFERS) {
        State->Offers[State->OfferCount].InstanceGuid = *InstanceGuid;
        State->Offers[State->OfferCount].ClassId = ClassId;
        State->Offers[State->OfferCount].Allowed = Allowed;
        State->Offers[State->OfferCount].Offered = TRUE;
        State->OfferCount++;
    }
    ExReleasePushLockExclusiveEx(&State->TableLock, 0);
}

/* ------------------------------------------------------------------ */
/* Offer path                                                         */
/* ------------------------------------------------------------------ */

/*
 * One VMBus offer: decide, record, and signal through the DPC event rather than
 * blocking a worker thread.
 * GAP: the offer message layout.
 */
static NTSTATUS
VpHandleOffer(_Inout_ PVP_STATE State, _In_ const GUID *InstanceGuid, _In_ ULONG ClassId)
{
    BOOLEAN allowed;

    if (!ExAcquireRundownProtection(&State->Rundown)) {
        return STATUS_UNSUCCESSFUL;
    }

    allowed = VpIsOfferAllowed(State, ClassId);
    VpRecordOffer(State, InstanceGuid, ClassId, allowed);

    /* DPC-level wait: the completion side is signalled from the DPC. */
    (VOID)ExQueueDpcEventWait(State->DpcEvent, NULL);

    ExReleaseRundownProtection(&State->Rundown);
    return allowed ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VpDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVP_STATE state = (PVP_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    GUID instanceGuid;
    NTSTATUS status;

    /* GAP: the IOCTL that carries an offer. */
    RtlZeroMemory(&instanceGuid, sizeof(instanceGuid));
    status = VpHandleOffer(state, &instanceGuid,
                           stack->Parameters.DeviceIoControl.InputBufferLength);

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
VpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    UNICODE_STRING name;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vp, sizeof(g_Vp));
    ExInitializeRundownProtection(&g_Vp.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, sizeof(VP_STATE), &name,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vp.Self = deviceObject;

    /*
     * The descriptor is applied AFTER creation in the original:
     * ObOpenObjectByPointer then ZwSetSecurityObject. The DDK header set exposes
     * no ACL types, so the text is recorded rather than compiled.
     */
    (VOID)g_Sddl;

    status = ExCreateDpcEvent(0, &g_Vp.DpcEvent);
    if (!NT_SUCCESS(status)) {
        g_Vp.DpcEvent = NULL;
    }

    /* GAP: the class policy values are read from \Control\Class. */
    (VOID)g_ClassKey;
    (VOID)g_ValueNoDisplayClass;
    (VOID)g_ValueNoUseClass;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = VpDeviceControl;

    (VOID)&ExCancelDpcEventWait;
    (VOID)&ExDeleteDpcEvent;
    return STATUS_SUCCESS;
}
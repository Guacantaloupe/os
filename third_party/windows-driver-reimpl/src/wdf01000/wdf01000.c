/*
 * wdf01000.c — Clean-room C reimplementation of Microsoft's Wdf01000.sys
 *                ("Kernel Mode Driver Framework Runtime", 975 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Kernel Mode Driver Framework Runtime"; 975 KB and two imports - ntoskrnl and WDFLDR. Strings include the version values, three
 *    verifier settings and the WUDF companion configuration.
 * 2. KMDF is two components: WDFLDR loads a driver and binds it to a matching runtime by reading the version stamped into the image, and this IS that
 *    runtime, implementing every WdfXxx function. The name's 01000 is a version, and several runtimes coexist - which is the design's point: a KMDF driver
 *    does not statically link the framework, so KMDF can be updated without recompiling every driver. The price is one more indirect call in every path.
 * 3. Dozens of drivers in this project import WDFLDR, so this is the most depended-upon framework alongside FltMgr and NDIS - but at a higher level. Those
 *    two abstract a DOMAIN, file system filtering and networking; this abstracts driver LIFECYCLE and OBJECT MODEL. That is the difference between a
 *    domain framework and an infrastructure framework.
 * 4. VerifierAllocateFailCount is the second fault-injection mechanism here, after nvdimm's health-check failures, and it injects ALLOCATION FAILURE on
 *    the Nth call. That exists because a driver's out-of-memory paths are almost impossible to exercise naturally - you cannot arrange for the system to
 *    fail precisely the allocation you care about - so the framework lets you. Error paths need testing as much as success paths, and the only practical
 *    way is to manufacture the error.
 * 5. VerifyDownLevel tests a driver against an OLDER runtime than it asks for, which exposes the gap between the version a driver declares and the versions
 *    it actually works on - the gap runtime binding exists to manage.
 * 6. WUDF\CompanionConfigurations appearing in a KMDF runtime is the companion mechanism: a user-mode driver pairs with a kernel-mode one for the low-level
 *    work UMDF cannot do, such as interrupts. User-mode driver, kernel-mode helper, formalised - the same division as AppvStrm's kernel interceptor plus
 *    user-mode fetcher, but with a real pairing contract.
 * 7. The project's extensibility can now be drawn completely: three frameworks of about 3.4 megabytes - this one for infrastructure, FltMgr for file system
 *    filters, NDIS for networking - carry the vast majority of the 334 drivers analysed. And they all follow one pattern: a registration call, a per-object
 *    instance, a queue, an optional ordering rule and a control channel. Windows absorbs third-party code through three frameworks; Linux does the opposite,
 *    giving each subsystem its own simpler interface. That contrast is among the most valuable conclusions here.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full object model.
 *  - The power state machine.
 *  - I/O queue scheduling.
 *  - The verifier implementation.
 *  - The WDFLDR interface.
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

#define WF_POOL_TAG 0x66647700u   /* 'wdf ' */
#define WF_MAX_OBJECTS 8
#define WF_MAX_QUEUES 4

/* Observed strings. */
static const WCHAR g_ValueMajorVersion[] = L"WdfMajorVersion";
static const WCHAR g_ValueMinorVersion[] = L"WdfMinorVersion";
static const WCHAR g_ValueBreakOnError[] = L"DbgBreakOnError";
static const WCHAR g_ValueAllocateFailCount[] = L"VerifierAllocateFailCount";
static const WCHAR g_ValueVerifyDownLevel[] = L"VerifyDownLevel";
static const WCHAR g_LogPages[] = L"LogPages";
static const WCHAR g_LogPreciseTimeStamp[] = L"LogPreciseTimeStamp";
static const WCHAR g_CompanionKey[] = L"WUDF\\CompanionConfigurations";
static const WCHAR g_CompanionServices[] = L"CompanionServiceList";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";

/* The four object kinds the skeleton models. */
typedef enum _WF_OBJECT_KIND {
    WfObjectDevice = 0,
    WfObjectQueue,
    WfObjectRequest,
    WfObjectMemory
} WF_OBJECT_KIND;

/* Power states, as KMDF models them. */
typedef enum _WF_POWER {
    WfPowerWorking = 0,             /* D0 */
    WfPowerLow,
    WfPowerOff
} WF_POWER;

typedef struct _WF_OBJECT {
    ULONG           ObjectId;
    WF_OBJECT_KIND  Kind;
    WF_POWER        Power;
    ULONG           References;
    BOOLEAN         Valid;
} WF_OBJECT, *PWF_OBJECT;

typedef struct _WF_QUEUE {
    ULONG       QueueId;
    ULONG       Depth;
    ULONG       Pending;
    ULONG       Dispatched;
    BOOLEAN     PowerManaged;       /* the queue stops dispatching when the device leaves D0 */
    BOOLEAN     Active;
} WF_QUEUE, *PWF_QUEUE;

typedef struct _WF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WF_OBJECT       Objects[WF_MAX_OBJECTS];
    ULONG           ObjectCount;
    WF_QUEUE        Queues[WF_MAX_QUEUES];
    ULONG           QueueCount;
    ULONG           MajorVersion;
    ULONG           MinorVersion;
    ULONG           Allocations;
    ULONG           InjectedFailures;   /* the verifier's allocation failures */
    ULONG           AllocateFailCount;  /* fail on this allocation, and only this one */
    ULONG           Dispatched;
    BOOLEAN         DownLevelVerified;
    BOOLEAN         BreakOnError;
    EX_RUNDOWN_REF  Rundown;
} WF_STATE, *PWF_STATE;

static WF_STATE g_Wf;

/* ------------------------------------------------------------------ */
/* Allocation with injection                                         */
/* ------------------------------------------------------------------ */

/*
 * The verifier can fail exactly one allocation on request, because a driver's out-of-memory path cannot be exercised any other way: you cannot arrange for the
 * system to fail the allocation you care about at the moment you care about. Error paths deserve tests as much as success paths.
 */
static NTSTATUS
WfAllocate(_Inout_ PWF_STATE State, _Out_ PULONG ObjectId)
{
    KIRQL irql;
    PWF_OBJECT object;

    State->Allocations++;

    /* The injection: fail on the Nth allocation and only the Nth. */
    if (State->AllocateFailCount != 0 && State->Allocations == State->AllocateFailCount) {
        State->InjectedFailures++;
        (VOID)g_ValueAllocateFailCount;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ObjectCount >= WF_MAX_OBJECTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    object = &State->Objects[State->ObjectCount++];
    RtlZeroMemory(object, sizeof(*object));
    object->ObjectId = State->ObjectCount;
    object->Kind = WfObjectDevice;
    object->Power = WfPowerWorking;
    object->References = 1;
    object->Valid = TRUE;
    *ObjectId = object->ObjectId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static VOID
WfDeleteObject(_Inout_ PWF_STATE State, _In_ ULONG ObjectId)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        if (State->Objects[i].ObjectId != ObjectId) {
            continue;
        }
        if (State->Objects[i].References > 0) {
            State->Objects[i].References--;
        }
        if (State->Objects[i].References == 0) {
            State->Objects[i].Valid = FALSE;
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Queues                                                            */
/* ------------------------------------------------------------------ */

/*
 * A power-managed queue stops dispatching when the device leaves D0 - which is how KMDF makes the power transition safe without every driver reimplementing
 * it.
 */
static NTSTATUS
WfCreateQueue(_Inout_ PWF_STATE State, _In_ ULONG Depth, _In_ BOOLEAN PowerManaged,
              _Out_ PULONG QueueId)
{
    KIRQL irql;
    PWF_QUEUE queue;

    if (Depth == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->QueueCount >= WF_MAX_QUEUES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    queue = &State->Queues[State->QueueCount++];
    RtlZeroMemory(queue, sizeof(*queue));
    queue->QueueId = State->QueueCount;
    queue->Depth = Depth;
    queue->PowerManaged = PowerManaged;
    queue->Active = TRUE;
    *QueueId = queue->QueueId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
WfSubmitRequest(_Inout_ PWF_STATE State, _In_ ULONG QueueId, _In_ WF_POWER DevicePower)
{
    ULONG i;

    for (i = 0; i < State->QueueCount; i++) {
        PWF_QUEUE queue = &State->Queues[i];

        if (queue->QueueId != QueueId || !queue->Active) {
            continue;
        }
        if (queue->PowerManaged && DevicePower != WfPowerWorking) {
            return STATUS_UNSUCCESSFUL;     /* no dispatch outside D0 */
        }
        if (queue->Pending >= queue->Depth) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        queue->Pending++;
        queue->Dispatched++;
        State->Dispatched++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
WfOnPowerChange(_Inout_ PWF_STATE State, _In_ ULONG ObjectId, _In_ WF_POWER NewPower)
{
    ULONG i;

    for (i = 0; i < State->ObjectCount; i++) {
        if (State->Objects[i].ObjectId == ObjectId) {
            State->Objects[i].Power = NewPower;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Runtime binding                                                   */
/* ------------------------------------------------------------------ */

/*
 * WDFLDR binds a driver to a runtime by version, which is why the major and minor values exist: a driver declaring 1.15 must not silently run on 1.13.
 * VerifyDownLevel is how a developer checks whether it would anyway.
 */
static NTSTATUS
WfBindRuntime(_Inout_ PWF_STATE State, _In_ ULONG DriverMajor, _In_ ULONG DriverMinor,
              _In_ BOOLEAN VerifyDownLevel)
{
    State->MajorVersion = 1;
    State->MinorVersion = 15;

    if (DriverMajor > State->MajorVersion) {
        return STATUS_UNSUCCESSFUL;         /* wants a runtime that does not exist here */
    }
    if (VerifyDownLevel) {
        /* Pretend to be older and see whether the driver still works. */
        State->DownLevelVerified = TRUE;
        (VOID)g_ValueVerifyDownLevel;
    }
    (VOID)g_ValueMajorVersion;
    (VOID)g_ValueMinorVersion;
    (VOID)DriverMinor;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* UMDF companion                                                    */
/* ------------------------------------------------------------------ */

/*
 * A user-mode driver can pair with a kernel-mode one for what user mode cannot do, such as taking an interrupt. Formalised helper.
 */
static NTSTATUS
WfRegisterCompanion(_Inout_ PWF_STATE State, _In_ ULONG CompanionServices)
{
    if (CompanionServices == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    (VOID)g_CompanionKey;
    (VOID)g_CompanionServices;
    (VOID)g_Sddl;
    (VOID)g_LogPages;
    (VOID)g_LogPreciseTimeStamp;
    (VOID)g_ValueBreakOnError;
    (VOID)State;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
WfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG objectId = 0;
    ULONG queueId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wf, sizeof(g_Wf));
    KeInitializeSpinLock(&g_Wf.Lock);
    ExInitializeRundownProtection(&g_Wf.Rundown);
    g_Wf.AllocateFailCount = 2;         /* inject a failure on the second allocation */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wf.Self = deviceObject;

    /* First allocation succeeds, second is injected-failed by the verifier, third succeeds; a queue refuses work outside D0. */
    (VOID)WfAllocate(&g_Wf, &objectId);
    (VOID)WfAllocate(&g_Wf, &objectId);     /* injected failure */
    (VOID)WfAllocate(&g_Wf, &objectId);
    (VOID)WfBindRuntime(&g_Wf, 1, 15, TRUE);
    (VOID)WfCreateQueue(&g_Wf, 8, TRUE, &queueId);
    (VOID)WfSubmitRequest(&g_Wf, queueId, WfPowerWorking);
    WfOnPowerChange(&g_Wf, objectId, WfPowerLow);
    (VOID)WfSubmitRequest(&g_Wf, queueId, WfPowerLow);   /* refused: power-managed queue */
    (VOID)WfRegisterCompanion(&g_Wf, 1);
    WfDeleteObject(&g_Wf, objectId);

    /* The object model, the power state machine and the WDFLDR binding are GAPs: wdf.h is not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WfPassThrough;
    return STATUS_SUCCESS;
}
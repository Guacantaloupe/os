/*
 * executioncontext.c — Clean-room C reimplementation of Microsoft's ExecutionContext.sys
 *                       ("CPU Scheduler for High Performance I/O", 143 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "CPU Scheduler for High Performance I/O"; four DLLs - ntoskrnl, NDIS, WppRecorder and
 *    WDFLDR. The SDDL is "O:SYD:P(A;;GA;;;UD)" and the O: prefix is a first for this project.
 * 2. That prefix matters. Everywhere else the SDDL began with D:P(...) and said nothing about the OWNER, but with a
 *    protected DACL only the owner may change permissions - so if the owner is whoever created the object, the creator
 *    can later rewrite the ACL. "O:SY" states that the owner is SYSTEM, which means even the creating process cannot
 *    change who may use this. It goes a step further than rassstp's "Local Service and System only": that constrained the
 *    accessors, this constrains the owner.
 * 3. cpu_%lu and \Device\ExecutionContext%04zu say what an execution context IS: a CPU, a set of resources bound to it and
 *    a dedicated processing path. The purpose is to keep high-performance I/O on one core - because crossing cores costs
 *    locks, invalidates caches line by line, and puts NUMA distance between the interrupt and the processing. The %04zu
 *    uses size_t because these are numbered per CPU and per flow, and zero-padding keeps the names sortable.
 * 4. Default and Balanced are power profiles, and NETSETUPPKEY_Operational_ExecutionContextProfileSource ties the policy to
 *    them: under energy saver fewer dedicated cores, under high performance more. The same feature behaves differently
 *    depending on the power plan, as with intelppm's P-state management.
 * 5. NdisRegisterUserThreadExitCallback exposes the lifecycle problem. Contexts are created at user request, so if the
 *    requesting thread exits and the driver does not notice, the context leaks - permanently holding a core's worth of
 *    resources. Registering for thread exit is how that is prevented, the same concern as TsUsbFlt's guid recycling and
 *    afunix's bounded buckets: user-mode resources need kernel-side lifetime tracking.
 * 6. The architectural insight is worth stating plainly. A general scheduler is built for FAIRNESS - it migrates threads
 *    and shares time slices. High-performance I/O needs DETERMINISM: interrupt and processing on the same core, no
 *    interference from other workloads, warm caches. The only answer is to isolate a core and give it away, trading
 *    universality for predictability. This driver admits that fairness and determinism cannot both be had and chooses, in
 *    a narrow domain, to give up fairness.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Exactly which resources a context binds.
 *  - The NDIS integration.
 *  - The power profile mapping.
 *  - Thread-exit handling.
 *  - Multi-core allocation policy.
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

#define EC_POOL_TAG 0x78636565u   /* 'eecx' */
#define EC_MAX_CONTEXTS 4

/* Observed strings. */
static const WCHAR g_DeviceNameFormat[] = L"\\Device\\ExecutionContext%04zu";
static const WCHAR g_ControlDevice[] = L"\\DosDevices\\EcNetworkControl";
static const WCHAR g_CpuNameFormat[] = L"cpu_%lu";
static const WCHAR g_ProfileDefault[] = L"Default";
static const WCHAR g_ProfileBalanced[] = L"Balanced";
static const WCHAR g_ProfileSourceKey[] = L"NETSETUPPKEY_Operational_ExecutionContextProfileSource";
/* Owner is SYSTEM and the DACL is protected: not even the creator can widen it. */
static const WCHAR g_Sddl[] = L"O:SYD:P(A;;GA;;;UD)";

/* The power profile decides how many dedicated cores are acceptable. */
typedef enum _EC_PROFILE {
    EcProfileBalanced = 0,          /* the default: few dedicated cores */
    EcProfileHighPerformance
} EC_PROFILE;

typedef struct _EC_CONTEXT {
    ULONG       ContextIndex;
    ULONG       CpuNumber;
    EC_PROFILE  Profile;
    ULONG       CreatorThreadId;
    ULONG64     IoRequests;
    ULONG       CpuMigrations;      /* should stay zero: that is the whole point */
    BOOLEAN     Active;
    BOOLEAN     CreatorExited;
} EC_CONTEXT, *PEC_CONTEXT;

typedef struct _EC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    EC_CONTEXT      Contexts[EC_MAX_CONTEXTS];
    ULONG           ContextCount;
    EC_PROFILE      CurrentProfile;
    ULONG           LeakedContexts;     /* created by a thread that exited */
    ULONG           CleanupCallbacks;
    BOOLEAN         ProfilesWired;
    EX_RUNDOWN_REF  Rundown;
} EC_STATE, *PEC_STATE;

static EC_STATE g_Ec;

/* ------------------------------------------------------------------ */
/* Contexts                                                          */
/* ------------------------------------------------------------------ */

/*
 * A context pins work to one CPU. The number is four digits wide because these are allocated per CPU and per flow and the
 * names have to stay sortable.
 * GAP: which NDIS resources are bound to the context.
 */
static NTSTATUS
EcCreateContext(_Inout_ PEC_STATE State, _In_ ULONG CpuNumber, _In_ ULONG CreatorThreadId,
                _Out_ PULONG ContextIndex)
{
    KIRQL irql;
    PEC_CONTEXT context;

    if (CpuNumber > 4095) {
        return STATUS_INVALID_PARAMETER;    /* four-digit naming implies a bound */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ContextCount >= EC_MAX_CONTEXTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    context = &State->Contexts[State->ContextCount++];
    RtlZeroMemory(context, sizeof(*context));
    context->ContextIndex = State->ContextCount;
    context->CpuNumber = CpuNumber;
    context->Profile = State->CurrentProfile;
    context->CreatorThreadId = CreatorThreadId;
    context->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *ContextIndex = context->ContextIndex;
    (VOID)g_DeviceNameFormat;
    (VOID)g_ControlDevice;
    (VOID)g_CpuNameFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* I/O                                                               */
/* ------------------------------------------------------------------ */

/*
 * The counter that matters is migrations, and it should never move: a context whose work hops cores has lost its reason
 * to exist, and seeing the counter rise is the only way to know that the affinity is not holding.
 */
static NTSTATUS
EcHandleIo(_Inout_ PEC_STATE State, _In_ ULONG ContextIndex, _In_ BOOLEAN OnExpectedCpu)
{
    ULONG i;

    for (i = 0; i < State->ContextCount; i++) {
        PEC_CONTEXT context = &State->Contexts[i];

        if (context->ContextIndex != ContextIndex || !context->Active) {
            continue;
        }
        if (!OnExpectedCpu) {
            context->CpuMigrations++;       /* the dedicated path failed to keep it */
            return STATUS_UNSUCCESSFUL;
        }
        context->IoRequests++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Lifetime                                                          */
/* ------------------------------------------------------------------ */

/*
 * A context created by a user thread must die with that thread, or it holds a core's resources forever. Registering for
 * thread exit is how the driver learns; without it the leak is silent.
 */
static VOID
EcOnCreatorThreadExit(_Inout_ PEC_STATE State, _In_ ULONG ThreadId)
{
    ULONG i;

    for (i = 0; i < State->ContextCount; i++) {
        PEC_CONTEXT context = &State->Contexts[i];

        if (context->CreatorThreadId != ThreadId) {
            continue;
        }
        context->CreatorExited = TRUE;
        context->Active = FALSE;
        State->CleanupCallbacks++;
        return;
    }
}

/*
 * A leak detector, not a leak fixer: a context whose creator is gone but which is still active means the callback never
 * fired, and that is worth knowing rather than hiding.
 */
static ULONG
EcCountLeaked(_Inout_ PEC_STATE State)
{
    ULONG i;

    for (i = 0; i < State->ContextCount; i++) {
        if (State->Contexts[i].CreatorExited && State->Contexts[i].Active) {
            State->LeakedContexts++;
        }
    }
    return State->LeakedContexts;
}

/* ------------------------------------------------------------------ */
/* Profile                                                           */
/* ------------------------------------------------------------------ */

/*
 * The policy follows the power plan: more dedicated cores under high performance, fewer under balanced, because a core
 * given away is a core that cannot be idled.
 */
static NTSTATUS
EcSetProfile(_Inout_ PEC_STATE State, _In_ EC_PROFILE Profile)
{
    if (Profile != EcProfileBalanced && Profile != EcProfileHighPerformance) {
        return STATUS_INVALID_PARAMETER;
    }
    State->CurrentProfile = Profile;
    State->ProfilesWired = TRUE;
    if (Profile == EcProfileBalanced) {
        (VOID)g_ProfileBalanced;
    } else {
        (VOID)g_ProfileDefault;
    }
    (VOID)g_ProfileSourceKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
EcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG contextIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ec, sizeof(g_Ec));
    KeInitializeSpinLock(&g_Ec.Lock);
    ExInitializeRundownProtection(&g_Ec.Rundown);
    g_Ec.CurrentProfile = EcProfileBalanced;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ec.Self = deviceObject;

    /* A context on CPU 3 created by thread 4242: I/O on the right core, then the creator exits. */
    (VOID)EcSetProfile(&g_Ec, EcProfileHighPerformance);
    (VOID)EcCreateContext(&g_Ec, 3, 4242, &contextIndex);
    (VOID)EcHandleIo(&g_Ec, contextIndex, TRUE);
    (VOID)EcHandleIo(&g_Ec, contextIndex, FALSE);   /* migrated: the affinity failed */
    EcOnCreatorThreadExit(&g_Ec, 4242);
    (VOID)EcCountLeaked(&g_Ec);

    (VOID)g_Sddl;
    /* The KMDF registration, the NDIS integration and the thread-exit callback are GAPs: wdf.h, ndis.h and the callback
     * registration are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = EcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = EcPassThrough;
    return STATUS_SUCCESS;
}
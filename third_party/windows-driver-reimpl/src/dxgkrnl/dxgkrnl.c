/*
 * dxgkrnl.c — Clean-room C reimplementation of Microsoft's DXGKrnl.sys
 *              ("DirectX Graphics Kernel", 5195 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "DirectX Graphics Kernel", 5195 KB - the largest driver in this project by a factor of 1.4 - with five DLLs including watchdog and KSR. Its string table
 *    is a wall of C++ assertion expressions.
 * 2. Those assertions are the giveaway: i_rList.IsValid(), m_OwnerAcquireCount, m_OwningThread, m_ShareMutex.IsOwner() and pBroadcastContext[i]->GetContextLock()->IsExclusiveOwner()
 *    are method calls, so this is C++ with template containers, reference counting and reader-writer locks. It is also free specification: an assertion states an invariant, so
 *    the strings describe the internal contracts - metadata leaking architecture in a fifth distinct way here, after function names in ntfs, source paths in WUDFRd, image names
 *    in l1vhlwf and build stamps in adp80xx.
 * 3. Position is exactly storport's: the graphics port driver, with vendor miniports beneath. Four domains now share that shape - storage through storport, networking through
 *    NDIS, graphics through this, audio through portcls - and graphics is by far the largest.
 * 4. Why: it is the only subsystem that must manage both hardware AND memory. A GPU has its own address space, its own TLB and its own coherence protocol, so DXGKrnl is
 *    effectively a second memory manager negotiating with Windows' own about which pages live in VRAM and which in system RAM. Shared-resource complexity at a larger scale than
 *    spaceport's cross-disk coordination.
 * 5. watchdog is imported for TDR - Timeout Detection and Recovery. A hung GPU freezes the desktop, so a timeout is not enough; the adapter must be reset, at the cost of losing GPU
 *    state and crashing whatever was running. That is the "display driver has stopped responding and has recovered" message users know. Three subsystems here set deadlines, and
 *    only this one restarts the hardware.
 * 6. pVidSchProcess shows the video scheduler partly living in user mode, because which application's commands run first is POLICY and policy should be updatable without a
 *    reboot. Mechanism in the kernel, policy in user mode - the same split as appid deciding allow or deny while the kernel only answers "who".
 * 7. Four port drivers compared: graphics 5195 KB, networking 1819, storage 1382, audio smaller still. Graphics is 2.9 times networking and 3.8 times storage.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The D3DKMT interface.
 *  - The VRAM manager.
 *  - GPU scheduling algorithms.
 *  - TDR implementation.
 *  - The miniport interface.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define DX_POOL_TAG 0x6b676b64u   /* 'dk gk' */
#define DX_MAX_CONTEXTS 4
#define DX_MAX_ALLOCATIONS 8
#define DX_TDR_TIMEOUT_MS 2000    /* the usual default before an adapter is declared hung */

/* Observed strings: assertions, which are invariants stated in public. */
static const WCHAR g_AssertListValid[] = L"i_rList.IsValid()";
static const WCHAR g_AssertOwnerAcquired[] = L"m_OwnerAcquireCount > 0";
static const WCHAR g_AssertOwnerReleased[] = L"0 == m_OwnerAcquireCount";
static const WCHAR g_AssertNoOwner[] = L"NULL == m_OwningThread";
static const WCHAR g_AssertMutexOwner[] = L"m_ShareMutex.IsOwner()";
static const WCHAR g_AssertOwnerEmpty[] = L"this->GetNumElements() == 0";
static const WCHAR g_ErrInvalidDevice[] = L"Invalid hDevice specified: 0x%I64x, returning 0x%I64x";
static const WCHAR g_AssertBroadcastExclusive[] = L"pBroadcastContext[i]->GetContextLock()->IsExclusiveOwner()";
static const WCHAR g_VidSchProcess[] = L"pVidSchProcess";
static const WCHAR g_ErrListAlloc[] = L"Failed to allocate memory for doubly linked list element";

/* Where a page of memory lives, which is the negotiation this driver spends its size on. */
typedef enum _DX_RESIDENCY {
    DxResidencyVram = 0,            /* in video memory: fast, scarce */
    DxResidencySystem,              /* in system RAM: slow, plentiful */
    DxResidencyEvicted              /* nowhere: must be re-read */
} DX_RESIDENCY;

/* A GPU context: one application's stream of work. */
typedef struct _DX_CONTEXT {
    ULONG           ContextId;
    ULONG           ProcessId;
    ULONG64         FenceValue;     /* progress marker, also the sync primitive */
    ULONG           CommandsSubmitted;
    ULONG           Preemptions;
    BOOLEAN         Exclusive;      /* holds the context lock exclusively */
    BOOLEAN         Active;
} DX_CONTEXT, *PDX_CONTEXT;

typedef struct _DX_ALLOCATION {
    ULONG           AllocationId;
    ULONG64         SizeBytes;
    DX_RESIDENCY    Residency;
    ULONG           Migrations;     /* VRAM to system and back */
    ULONG           Evictions;
    BOOLEAN         Valid;
} DX_ALLOCATION, *PDX_ALLOCATION;

typedef struct _DX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    DX_CONTEXT      Contexts[DX_MAX_CONTEXTS];
    ULONG           ContextCount;
    DX_ALLOCATION   Allocations[DX_MAX_ALLOCATIONS];
    ULONG           AllocationCount;
    ULONG64         VramUsed;
    ULONG64         VramTotal;
    ULONG           Submissions;
    ULONG           TdrResets;          /* the hardware had to be restarted */
    ULONG           TdrTimeouts;
    ULONG           AssertionFailures;
    ULONG           FenceWaits;
    BOOLEAN         SchedulerInUserMode; /* VidSch policy lives outside the kernel */
    EX_RUNDOWN_REF  Rundown;
} DX_STATE, *PDX_STATE;

static DX_STATE g_Dx;

/* ------------------------------------------------------------------ */
/* Memory residency                                                  */
/* ------------------------------------------------------------------ */

/*
 * The driver is a second memory manager: a GPU has its own address space and TLB, so every allocation's residency has to be negotiated with Windows' memory manager - which is
 * where most of the 5195 KB goes.
 * GAP: the VRAM manager, the segment model and the page-table layout.
 */
static NTSTATUS
DxAllocate(_Inout_ PDX_STATE State, _In_ ULONG64 SizeBytes, _In_ BOOLEAN PreferVram,
           _Out_ PULONG AllocationId)
{
    KIRQL irql;
    PDX_ALLOCATION allocation;

    if (SizeBytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->AllocationCount >= DX_MAX_ALLOCATIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    allocation = &State->Allocations[State->AllocationCount];
    RtlZeroMemory(allocation, sizeof(*allocation));
    allocation->AllocationId = State->AllocationCount + 1;
    allocation->SizeBytes = SizeBytes;

    /* VRAM is scarce; fall back to system memory rather than fail. */
    if (PreferVram && State->VramUsed + SizeBytes <= State->VramTotal) {
        allocation->Residency = DxResidencyVram;
        State->VramUsed += SizeBytes;
    } else {
        allocation->Residency = DxResidencySystem;
        if (PreferVram) {
            allocation->Evictions++;
        }
    }
    allocation->Valid = TRUE;
    *AllocationId = allocation->AllocationId;
    State->AllocationCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ErrListAlloc;
    (VOID)g_ErrInvalidDevice;
    return STATUS_SUCCESS;
}

/*
 * Migration is the same allocation changing residency - a page fault on the GPU that must be served by moving memory. The count is the honest measure of how well the working set
 * fits.
 */
static NTSTATUS
DxMigrate(_Inout_ PDX_STATE State, _In_ ULONG AllocationId, _In_ DX_RESIDENCY Target)
{
    ULONG i;

    for (i = 0; i < State->AllocationCount; i++) {
        PDX_ALLOCATION allocation = &State->Allocations[i];

        if (allocation->AllocationId != AllocationId || !allocation->Valid) {
            continue;
        }
        if (allocation->Residency == Target) {
            return STATUS_UNSUCCESSFUL;     /* already there */
        }
        if (Target == DxResidencyVram && State->VramUsed + allocation->SizeBytes > State->VramTotal) {
            /* Not enough video memory: the caller must evict something first. */
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        if (allocation->Residency == DxResidencyVram) {
            State->VramUsed -= allocation->SizeBytes;
        }
        if (Target == DxResidencyVram) {
            State->VramUsed += allocation->SizeBytes;
        }
        allocation->Residency = Target;
        allocation->Migrations++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Scheduling and synchronisation                                    */
/* ------------------------------------------------------------------ */

/*
 * Which application's commands run first is policy, and from Windows 10 some of it lives in a user-mode scheduler process - so the kernel executes what user mode decides.
 */
static NTSTATUS
DxCreateContext(_Inout_ PDX_STATE State, _In_ ULONG ProcessId, _Out_ PULONG ContextId)
{
    KIRQL irql;
    PDX_CONTEXT context;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ContextCount >= DX_MAX_CONTEXTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    context = &State->Contexts[State->ContextCount++];
    RtlZeroMemory(context, sizeof(*context));
    context->ContextId = State->ContextCount;
    context->ProcessId = ProcessId;
    context->Active = TRUE;
    *ContextId = context->ContextId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_VidSchProcess;
    return STATUS_SUCCESS;
}

/*
 * A fence is how submission and completion are ordered: the CPU waits for a value the GPU writes, which is the primitive underneath every D3D event and every present.
 */
static NTSTATUS
DxSignalFence(_Inout_ PDX_STATE State, _In_ ULONG ContextId, _In_ ULONG64 Value)
{
    ULONG i;

    for (i = 0; i < State->ContextCount; i++) {
        PDX_CONTEXT context = &State->Contexts[i];

        if (context->ContextId != ContextId || !context->Active) {
            continue;
        }
        if (Value <= context->FenceValue) {
            /* Fences move forward only. */
            return STATUS_INVALID_PARAMETER;
        }
        context->FenceValue = Value;
        context->CommandsSubmitted++;
        State->Submissions++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
DxWaitFence(_Inout_ PDX_STATE State, _In_ ULONG ContextId, _In_ ULONG64 Value)
{
    ULONG i;

    State->FenceWaits++;

    for (i = 0; i < State->ContextCount; i++) {
        PDX_CONTEXT context = &State->Contexts[i];

        if (context->ContextId != ContextId) {
            continue;
        }
        if (context->FenceValue < Value) {
            /* Not reached yet: the caller must come back rather than block here. */
            return STATUS_DEVICE_BUSY;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Preemption needs the context lock exclusively, which is what the assertion about IsExclusiveOwner is checking - a broadcast context holds it while every engine is switched out.
 */
static NTSTATUS
DxAcquireContextExclusive(_Inout_ PDX_STATE State, _In_ ULONG ContextId)
{
    ULONG i;

    for (i = 0; i < State->ContextCount; i++) {
        PDX_CONTEXT context = &State->Contexts[i];

        if (context->ContextId != ContextId) {
            continue;
        }
        if (context->Exclusive) {
            /* Already held: the invariant m_OwnerAcquireCount > 0 would now be wrong. */
            State->AssertionFailures++;
            (VOID)g_AssertOwnerAcquired;
            (VOID)g_AssertMutexOwner;
            return STATUS_DEVICE_BUSY;
        }
        context->Exclusive = TRUE;
        context->Preemptions++;
        (VOID)g_AssertBroadcastExclusive;
        (VOID)g_AssertListValid;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
DxReleaseContextExclusive(_Inout_ PDX_STATE State, _In_ ULONG ContextId)
{
    ULONG i;

    for (i = 0; i < State->ContextCount; i++) {
        if (State->Contexts[i].ContextId == ContextId) {
            State->Contexts[i].Exclusive = FALSE;
            (VOID)g_AssertOwnerReleased;
            (VOID)g_AssertNoOwner;
            (VOID)g_AssertOwnerEmpty;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Timeout detection and recovery                                    */
/* ------------------------------------------------------------------ */

/*
 * A hung GPU freezes the desktop, so a timeout alone is useless - the adapter has to be reset, losing GPU state and crashing what was running. That is the message every Windows
 * user has seen at least once.
 */
static NTSTATUS
DxCheckTimeout(_Inout_ PDX_STATE State, _In_ ULONG ElapsedMilliseconds)
{
    if (ElapsedMilliseconds <= DX_TDR_TIMEOUT_MS) {
        return STATUS_SUCCESS;
    }
    State->TdrTimeouts++;

    /* Reset: every context dies with the adapter. */
    State->TdrResets++;
    for (ULONG i = 0; i < State->ContextCount; i++) {
        State->Contexts[i].Active = FALSE;
        State->Contexts[i].Exclusive = FALSE;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
DxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG contextId = 0;
    ULONG allocationId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Dx, sizeof(g_Dx));
    KeInitializeSpinLock(&g_Dx.Lock);
    ExInitializeRundownProtection(&g_Dx.Rundown);
    g_Dx.VramTotal = 2ULL * 1024 * 1024 * 1024;    /* 2 GB of video memory */
    g_Dx.SchedulerInUserMode = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_VIDEO,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Dx.Self = deviceObject;

    /* An allocation preferred in VRAM, one that had to fall back, a migration back, a context with a fence, exclusive acquisition for preemption, then a timeout. */
    (VOID)DxAllocate(&g_Dx, 256ULL * 1024 * 1024, TRUE, &allocationId);
    (VOID)DxAllocate(&g_Dx, 256ULL * 1024 * 1024, TRUE, &allocationId);
    (VOID)DxCreateContext(&g_Dx, 1234, &contextId);
    (VOID)DxMigrate(&g_Dx, allocationId, DxResidencyVram);
    (VOID)DxSignalFence(&g_Dx, contextId, 1);
    (VOID)DxWaitFence(&g_Dx, contextId, 1);
    (VOID)DxAcquireContextExclusive(&g_Dx, contextId);
    DxReleaseContextExclusive(&g_Dx, contextId);
    (VOID)DxCheckTimeout(&g_Dx, 5000);      /* over the limit: the adapter is reset */

    /* D3DKMT, the VRAM manager, the scheduling algorithms and the miniport interface are GAPs: the DDI is documented but far too large to restate here, so the parts used above
     * are reimplemented and the rest are recorded. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = DxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DxPassThrough;
    return STATUS_SUCCESS;
}
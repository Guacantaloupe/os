/*
 * winhvr.c — Clean-room C reimplementation of Microsoft's winhvr.sys
 *            ("Windows Hypervisor Root Interface Driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Hypervisor Root Interface Driver"; two DLLs - ntoskrnl
 *    and HAL. Strings: \Driver\WinHvr, \KernelObjects\HvlWithdrawAllowed and DfssDisabled.
 * 2. Hyper-V is a Type-1 hypervisor: the hypervisor sits at the bottom and the ROOT
 *    PARTITION is the only partition that touches hardware directly; every guest reaches it
 *    over VMBus. winhvr is the root-partition side of that interface. The HAL import is what
 *    says so: real hardware access plus the hypervisor call path.
 *    It is the ground floor of a family this project has already built on: vmswitch imports
 *    it, the vmbkmcl clients sit on it, hvcrash and vkrnlintvsc use the hypervisor through it.
 *    Without winhvr a guest could not send a single message.
 * 3. HvlWithdrawAllowed is the interesting object, and it is a KERNEL EVENT
 *    (\KernelObjects\ namespace). Hvl is the hypervisor layer; "withdraw allowed" is a
 *    handshake. The hypervisor may want to take a piece of physical memory back from the root
 *    partition, or take a CPU away for hot-remove or power management. It must not do so while
 *    the root partition is still using it - that would corrupt a running kernel - so the two
 *    sides negotiate through this event. Coordinating revocation is one of the subtlest
 *    problems in virtualisation.
 * 4. DfssDisabled has the shape of the other feature-disabling switches in this project
 *    (pacer's DisableRecursionFix, tdx's TdxPrematureConnectIndDisabled, battc's storm window,
 *    kdnic's UseLegacyKdnic): a knob that exists because the feature sometimes has to be
 *    turned off.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The hypervisor call set used.
 *  - The withdrawal state machine.
 *  - What DfssDisabled actually disables.
 *  - Interaction with the root partition scheduler.
 *  - The granularity of memory withdrawal.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A1L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define HV_POOL_TAG 0x76776877u   /* 'whvv' */
#define HV_MAX_RESOURCES 8

/* Observed strings. */
static const WCHAR g_DriverName[] = L"\\Driver\\WinHvr";
static const WCHAR g_WithdrawEventName[] = L"\\KernelObjects\\HvlWithdrawAllowed";
static const WCHAR g_ValueDfssDisabled[] = L"DfssDisabled";

/* A resource the hypervisor may want back. */
typedef enum _HV_RESOURCE_KIND {
    HvResourceMemoryRange = 0,
    HvResourceProcessor
} HV_RESOURCE_KIND;

typedef enum _HV_RESOURCE_STATE {
    HvStateInUse = 0,
    HvStateReleasing,
    HvStateReleased
} HV_RESOURCE_STATE;

typedef struct _HV_RESOURCE {
    HV_RESOURCE_KIND    Kind;
    HV_RESOURCE_STATE   State;
    ULONG64             Base;           /* physical address, or processor index */
    ULONG64             Length;         /* bytes, or 1 for a processor */
    ULONG               WithdrawRequests;
    BOOLEAN             Pinned;
} HV_RESOURCE, *PHV_RESOURCE;

typedef struct _HV_STATE {
    PDRIVER_OBJECT  DriverObject;
    KSPIN_LOCK      Lock;
    HV_RESOURCE     Resources[HV_MAX_RESOURCES];
    ULONG           ResourceCount;
    PVOID           WithdrawEvent;      /* the kernel event above */
    ULONG           WithdrawalsAllowed;
    ULONG           WithdrawalsRefused;
    BOOLEAN         DfssDisabled;
    EX_RUNDOWN_REF  Rundown;
} HV_STATE, *PHV_STATE;

static HV_STATE g_Hv;

/* ------------------------------------------------------------------ */
/* Resources                                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS
HvRegisterResource(_Inout_ PHV_STATE State, _In_ HV_RESOURCE_KIND Kind, _In_ ULONG64 Base,
                   _In_ ULONG64 Length)
{
    KIRQL irql;
    PHV_RESOURCE resource;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ResourceCount >= HV_MAX_RESOURCES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    resource = &State->Resources[State->ResourceCount++];
    RtlZeroMemory(resource, sizeof(*resource));
    resource->Kind = Kind;
    resource->State = HvStateInUse;
    resource->Base = Base;
    resource->Length = Length;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Withdrawal handshake                                              */
/* ------------------------------------------------------------------ */

/*
 * This is the whole point of the driver's coordination role. A resource may only be handed to
 * the hypervisor once the root partition has let go of it; signalling the event means "yes,
 * you may take it now". Answering while still using the memory would corrupt a running kernel,
 * so BUSY is the correct answer in that case, not success.
 * GAP: the hypercall that completes the handover.
 */
static NTSTATUS
HvRequestWithdraw(_Inout_ PHV_STATE State, _In_ ULONG64 Base)
{
    ULONG i;

    for (i = 0; i < State->ResourceCount; i++) {
        PHV_RESOURCE resource = &State->Resources[i];

        if (resource->Base != Base) {
            continue;
        }
        resource->WithdrawRequests++;

        if (resource->Pinned || resource->State == HvStateReleasing) {
            State->WithdrawalsRefused++;
            return STATUS_DEVICE_BUSY;      /* still in use: refuse, do not risk it */
        }

        resource->State = HvStateReleasing;
        State->WithdrawalsAllowed++;
        (VOID)g_WithdrawEventName;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS
HvAcknowledgeWithdraw(_Inout_ PHV_STATE State, _In_ ULONG64 Base)
{
    ULONG i;

    for (i = 0; i < State->ResourceCount; i++) {
        PHV_RESOURCE resource = &State->Resources[i];

        if (resource->Base != Base || resource->State != HvStateReleasing) {
            continue;
        }
        resource->State = HvStateReleased;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

static VOID
HvPinResource(_Inout_ PHV_STATE State, _In_ ULONG64 Base, _In_ BOOLEAN Pinned)
{
    ULONG i;

    for (i = 0; i < State->ResourceCount; i++) {
        if (State->Resources[i].Base == Base) {
            State->Resources[i].Pinned = Pinned;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Hv, sizeof(g_Hv));
    KeInitializeSpinLock(&g_Hv.Lock);
    ExInitializeRundownProtection(&g_Hv.Rundown);
    g_Hv.DriverObject = DriverObject;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* One memory range and one processor, and a pinned range that must be refused. */
    (VOID)HvRegisterResource(&g_Hv, HvResourceMemoryRange, 0x10000000, 0x10000);
    (VOID)HvRegisterResource(&g_Hv, HvResourceProcessor, 4, 1);
    (VOID)HvRegisterResource(&g_Hv, HvResourceMemoryRange, 0x20000000, 0x10000);
    HvPinResource(&g_Hv, 0x20000000, TRUE);

    (VOID)HvRequestWithdraw(&g_Hv, 0x10000000);     /* allowed */
    (VOID)HvAcknowledgeWithdraw(&g_Hv, 0x10000000);
    (VOID)HvRequestWithdraw(&g_Hv, 0x20000000);     /* refused: pinned */

    (VOID)g_DriverName;
    (VOID)g_ValueDfssDisabled;
    /* The hypervisor call interface is a GAP: HvCall* is not declared in this header set, so
     * it is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HvPassThrough;
    return STATUS_SUCCESS;
}
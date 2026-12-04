/*
 * vpcivsp.c — Clean-room C reimplementation of Microsoft's vpcivsp.sys
 *               ("Virtual PCI VSP Driver", 259 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Virtual PCI VSP Driver"; five DLLs - ntoskrnl, WppRecorder, winhvr, KSR and WDFLDR. Strings include an SRIOVPROVIDER interface GUID, a
 *    \Callback\VidPhu object and MmioRemappingTimeoutSeconds.
 * 2. VSP means Virtual Service Provider: on VMBus a VSP lives in the host and serves, a VSC lives in the guest and consumes. So this is the host-side provider that makes PCI
 *    devices visible inside guests.
 * 3. The SRIOVPROVIDER interface is SR-IOV - Single Root I/O Virtualization - which carves a physical device into virtual functions a guest can drive directly. That is the
 *    difference between emulation, paravirtualisation over VMBus and hardware virtualisation: the first two are general and good, SR-IOV is fastest and tied to the hardware.
 *    Hyper-V supports all of them, and this driver is the SR-IOV path.
 * 4. \Callback\VidPhu, most likely physical function unit, registers for notification when the physical function changes state - removed, reset, failed. The dependency is real:
 *    every virtual function depends on its physical one, so the PF disappearing invalidates all the VFs and the guests must be told. Hardware dependency propagating upward.
 * 5. MmioRemappingTimeoutSeconds is the giveaway that MMIO cannot be passed through. A guest cannot touch physical MMIO without breaking isolation, so the host remaps it, and
 *    remapping can block while a device is busy - so there must be a timeout, because a frozen hypervisor call freezes the whole virtual machine. Hardware access needs a
 *    deadline.
 * 6. TELASSERT appears for the sixth time here, after security, input, power, Bluetooth, monitoring and now virtualisation - so it is a company-wide internal framework rather
 *    than one team's habit, alongside the bucket counter seen seven times.
 * 7. Four ways exist to give a guest a device, from full emulation at the bottom through paravirtualisation and SR-IOV to whole-device passthrough at the top, and this driver
 *    serves the third. The project's virtualisation layers now show three granularities: vmbus presents a whole bus, l1vhlwf presents a virtual PCI device to a nested
 *    hypervisor, and this presents a single PCI function.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SR-IOV VF assignment protocol.
 *  - MMIO remapping.
 *  - The winhvr interface.
 *  - PF state callback semantics.
 *  - The guest-side VSC.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define VV_POOL_TAG 0x69706376u   /* 'vcpi' */
#define VV_MAX_PF 2
#define VV_MAX_VF 8

/* Observed strings. */
static const WCHAR g_SriovProvider[] =
    L"\\??\\SRIOVPROVIDER#{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}";
static const WCHAR g_CallbackPf[] = L"\\Callback\\VidPhu";
static const WCHAR g_ValueMmioTimeout[] = L"MmioRemappingTimeoutSeconds";
static const WCHAR g_DeviceName[] = L"\\DosDevices\\vpcivsp";
static const WCHAR g_TelemetryAssert[] = L"TELASSERT";
static const WCHAR g_KmdfLibrary[] = L"KmdfLibrary";

/* A virtual function belongs to exactly one physical function. */
typedef struct _VV_PF {
    ULONG       PfId;
    ULONG       VfCount;
    ULONG       GuestId;
    BOOLEAN     Online;
    BOOLEAN     CallbackRegistered;
} VV_PF, *PVV_PF;

typedef struct _VV_VF {
    ULONG       VfId;
    ULONG       PfId;               /* the dependency that matters */
    ULONG       GuestId;
    ULONG64     MmioBase;
    ULONG64     MmioLength;
    ULONG       Remaps;
    BOOLEAN     Assigned;           /* given to a guest, so it can drive it directly */
    BOOLEAN     Valid;
} VV_VF, *PVV_VF;

typedef struct _VV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VV_PF           Pfs[VV_MAX_PF];
    ULONG           PfCount;
    VV_VF           Vfs[VV_MAX_VF];
    ULONG           VfCount;
    ULONG           MmioTimeoutSeconds;
    ULONG           Assignments;
    ULONG           RemapTimeouts;      /* a busy device stalled the remap */
    ULONG           DependencyInvalidations;   /* PF went away, taking its VFs */
    ULONG           ProviderInstances;
    EX_RUNDOWN_REF  Rundown;
} VV_STATE, *PVV_STATE;

static VV_STATE g_Vv;

/* ------------------------------------------------------------------ */
/* Physical function                                                 */
/* ------------------------------------------------------------------ */

/*
 * The PF's state is watched through a callback object because its VFs inherit the dependency: a PF removed, reset or failed invalidates every VF it carved out, and the guests
 * holding them have to be told rather than left with dead hardware.
 * GAP: the winhvr message channel and the SR-IOV capability negotiation.
 */
static NTSTATUS
VvAddPf(_Inout_ PVV_STATE State, _In_ ULONG GuestId, _Out_ PULONG PfId)
{
    KIRQL irql;
    PVV_PF pf;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PfCount >= VV_MAX_PF) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    pf = &State->Pfs[State->PfCount++];
    RtlZeroMemory(pf, sizeof(*pf));
    pf->PfId = State->PfCount;
    pf->GuestId = GuestId;
    pf->Online = TRUE;
    pf->CallbackRegistered = TRUE;
    *PfId = pf->PfId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_CallbackPf;
    (VOID)g_TelemetryAssert;
    (VOID)g_KmdfLibrary;
    (VOID)g_DeviceName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Virtual functions                                                 */
/* ------------------------------------------------------------------ */

/*
 * A VF is handed to one guest, which then drives it directly - that directness is what makes SR-IOV the fastest virtualisation and also what ties it to the hardware.
 */
static NTSTATUS
VvCreateVf(_Inout_ PVV_STATE State, _In_ ULONG PfId, _In_ ULONG GuestId,
           _Out_ PULONG VfId)
{
    KIRQL irql;
    PVV_VF vf;
    ULONG i;
    PVV_PF pf = NULL;

    for (i = 0; i < State->PfCount; i++) {
        if (State->Pfs[i].PfId == PfId) {
            pf = &State->Pfs[i];
            break;
        }
    }
    if (pf == NULL || !pf->Online) {
        return STATUS_INVALID_PARAMETER;    /* no physical function, no virtual one */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->VfCount >= VV_MAX_VF) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    vf = &State->Vfs[State->VfCount++];
    RtlZeroMemory(vf, sizeof(*vf));
    vf->VfId = State->VfCount;
    vf->PfId = PfId;
    vf->GuestId = GuestId;
    vf->Valid = TRUE;
    pf->VfCount++;
    *VfId = vf->VfId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_SriovProvider;
    State->ProviderInstances++;
    return STATUS_SUCCESS;
}

/*
 * MMIO is remapped rather than passed through, and the remap must have a deadline: a device that never answers would otherwise freeze the hypervisor call while the whole
 * virtual machine waits.
 */
static NTSTATUS
VvRemapMmio(_Inout_ PVV_STATE State, _In_ ULONG VfId, _In_ ULONG64 Length,
            _In_ ULONG64 GuestPhysicalBase, _In_ ULONG ElapsedSeconds, _Out_ PULONG64 HostBase)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->VfCount; i++) {
        PVV_VF vf = &State->Vfs[i];

        if (vf->VfId != VfId || !vf->Valid) {
            continue;
        }
        if (ElapsedSeconds > State->MmioTimeoutSeconds) {
            /* The device was busy: report rather than hang the guest. */
            State->RemapTimeouts++;
            (VOID)g_ValueMmioTimeout;
            return STATUS_IO_TIMEOUT;
        }
        vf->MmioBase = GuestPhysicalBase;
        vf->MmioLength = Length;
        vf->Remaps++;
        vf->Assigned = TRUE;
        State->Assignments++;
        *HostBase = GuestPhysicalBase;      /* abstracted: the host side of the mapping */
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * When a physical function leaves, every virtual function it carved out becomes invalid at once - so this is not one device disappearing but a whole family.
 */
static VOID
VvOnPfRemoved(_Inout_ PVV_STATE State, _In_ ULONG PfId)
{
    ULONG i;

    for (i = 0; i < State->PfCount; i++) {
        if (State->Pfs[i].PfId != PfId) {
            continue;
        }
        State->Pfs[i].Online = FALSE;
        for (ULONG v = 0; v < State->VfCount; v++) {
            if (State->Vfs[v].PfId == PfId) {
                State->Vfs[v].Valid = FALSE;
                State->DependencyInvalidations++;
            }
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
VvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG pfId = 0;
    ULONG vfA = 0;
    ULONG vfB = 0;
    ULONG64 hostBase = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vv, sizeof(g_Vv));
    KeInitializeSpinLock(&g_Vv.Lock);
    ExInitializeRundownProtection(&g_Vv.Rundown);
    g_Vv.MmioTimeoutSeconds = 30;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,   /* FILE_DEVICE_BUS, absent from the MinGW headers */
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vv.Self = deviceObject;

    /* A physical function with two virtual functions: one gets its MMIO remapped, the other hits the timeout, then the PF is removed and both die with it. */
    (VOID)VvAddPf(&g_Vv, 1, &pfId);
    (VOID)VvCreateVf(&g_Vv, pfId, 1, &vfA);
    (VOID)VvCreateVf(&g_Vv, pfId, 2, &vfB);
    (VOID)VvRemapMmio(&g_Vv, vfA, 0x10000, 0xF0000000ULL, 1, &hostBase);
    (VOID)VvRemapMmio(&g_Vv, vfB, 0x10000, 0xF0010000ULL, 60, &hostBase);   /* timed out */
    VvOnPfRemoved(&g_Vv, pfId);

    /* The winhvr channel, the SR-IOV capability negotiation and the callback semantics are GAPs: the VSP headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VvPassThrough;
    return STATUS_SUCCESS;
}
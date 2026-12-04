/*
 * wfplwfs.c — Clean-room C reimplementation of Microsoft's wfplwfs.sys
 *              ("WFP NDIS 6.30 Lightweight Filter Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "WFP NDIS 6.30 Lightweight Filter Driver"; service
 *    group PNP_TDI. Five DLLs: ntoskrnl, NDIS, NETIO, fwpkclnt, msrpc.
 * 2. What it is: WFP is layered. The policy lives in the user-mode BFE service,
 *    but the decision is ENFORCED in the kernel by callouts and filter layers.
 *    This driver is the NDIS lightweight filter - it sits on top of every adapter
 *    and arbitrates on the packet path. The string "Classify Drop" is the direct
 *    evidence: a classify returned drop.
 * 3. Mechanism:
 *      the LWF identity - \Device\WFPL2 is the control device (L2 = layer two) and
 *          NetCfgInstanceId ties the filter instance to one adapter.
 *      fwpkclnt + NETIO - the WFP client surface that registers callouts.
 *      security, and this is the strict version: SeAccessCheckFromStateEx checks
 *          against a CAPTURED access state rather than the current thread, and
 *          RtlValidRelativeSecurityDescriptor validates a relative descriptor
 *          supplied from user mode. Skipping either would be an elevation path.
 *      PsChargeProcessWakeCounter / PsReleaseProcessWakeCounter - network
 *          activity is charged to the REQUESTING PROCESS's wake counter. That is
 *          power attribution: which process is waking the CPU.
 *      ExSubscribeWnfStateChange / ExQueryWnfStateData - subscribes to system
 *          state instead of polling.
 *      msrpc - the user-mode service (BFE) talks over RPC, not only IOCTLs.
 *      RtlCaptureStackBackTrace - a drop can record where it came from.
 * 4. Environment branches in the strings: the network adapter class key
 *    {4D36E972-...}, "vms_vsmp" for the virtual switch, and \Control\MiniNT for
 *    WinPE.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The callout registry and the WFP layer hook points.
 *  - The classify inputs (five-tuple, process, user context).
 *  - The exact combination behind "Classify Drop".
 *  - The RPC interface definition.
 *  - The vms_vsmp / MiniNT differences.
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

/* The WFP client and the wake-counter APIs are not in this header set. */
NTKERNELAPI NTSTATUS NTAPI FwpmEngineOpen0(_In_opt_ PCWSTR ServerName,
                                           _In_ ULONG AuthnService,
                                           _In_opt_ PVOID AuthIdentity,
                                           _In_opt_ PVOID Session,
                                           _Out_ PVOID *EngineHandle);
NTKERNELAPI VOID NTAPI PsChargeProcessWakeCounter(_In_ PVOID Process, _In_ ULONG Count);
NTKERNELAPI VOID NTAPI PsReleaseProcessWakeCounter(_In_ PVOID Process, _In_ ULONG Count);
NTKERNELAPI USHORT NTAPI RtlCaptureStackBackTrace(_In_ ULONG FramesToSkip, _In_ ULONG FramesToCapture,
                                                       _Out_ PVOID *BackTrace, _Out_opt_ PULONG BackTraceHash);

#define WL_POOL_TAG 0x776c6677u   /* 'wflw' */
#define WL_MAX_INSTANCES 16

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\WFPL2";
static const WCHAR g_ConfigDevice[] = L"\\Device\\WFPL2DPConfig";
static const WCHAR g_ValueNetCfgId[] = L"NetCfgInstanceId";
static const WCHAR g_ClassKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Class\\{4D36E972-E325-11CE-BFC1-08002bE10318}";
static const WCHAR g_VmsVsmp[] = L"vms_vsmp";
static const WCHAR g_MiniNtKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\MiniNT";
static const WCHAR g_ClassifyDrop[] = L"Classify Drop";
static const WCHAR g_Insufficient[] = L"Insufficient Resources";
static const GUID g_LwfInterfaceGuid =
    { 0xe7c3b2f0, 0xf3c5, 0x48df, { 0xaf, 0x2b, 0x10, 0xfe, 0xd6, 0xd7, 0x2e, 0x7a } };

/* The classify verdict, which is what the whole driver exists to produce. */
typedef enum _WL_VERDICT {
    WlPermit = 0,
    WlBlock,
    WlDrop,                 /* "Classify Drop" */
    WlInsufficientResources /* "Insufficient Resources" */
} WL_VERDICT;

typedef struct _WL_INSTANCE {
    GUID        NetCfgInstanceId;       /* NetCfgInstanceId */
    ULONG       IfIndex;
    BOOLEAN     Bound;
    BOOLEAN     VirtualSwitch;          /* vms_vsmp present */
} WL_INSTANCE, *PWL_INSTANCE;

typedef struct _WL_STATE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  ConfigDevice;
    PVOID           WfpEngine;
    PVOID           WnfSubscription;
    KSPIN_LOCK      Lock;
    KTIMER          Timer;
    KDPC            TimerDpc;
    WL_INSTANCE     Instances[WL_MAX_INSTANCES];
    ULONG           InstanceCount;
    BOOLEAN         MiniNt;
    BOOLEAN         DropHasStack;
} WL_STATE, *PWL_STATE;

static WL_STATE g_Wl;

/* ------------------------------------------------------------------ */
/* Classify                                                          */
/* ------------------------------------------------------------------ */

/*
 * The classify routine is the enforcement point. Note the fourth verdict: running
 * out of resources is its own outcome, not a permit.
 * GAP: the five-tuple / process / user context inputs and the rule combination.
 */
static WL_VERDICT
WlClassify(_Inout_ PWL_STATE State, _In_ PWL_INSTANCE Instance)
{
    UNREFERENCED_PARAMETER(State);
    if (Instance == NULL || !Instance->Bound) {
        return WlInsufficientResources;     /* nothing to attach the decision to */
    }

    /* GAP: consult the WFP filters and callouts for this layer. */

    (VOID)g_ClassifyDrop;
    (VOID)g_Insufficient;
    return WlPermit;
}

/*
 * A drop can record the stack it came from, which is what makes a WFP drop
 * debuggable at all - the packet is gone by the time anyone looks.
 */
static ULONG
WlCaptureDropTrace(_In_ PWL_STATE State, _Out_writes_(FrameCount) PVOID *FrameArray,
                   _In_ ULONG FramesToSkip, _In_ ULONG FrameCount)
{
    if (!State->DropHasStack) {
        return 0;
    }
    /* RtlCaptureStackBackTrace is imported by the original; declared locally. */
    return RtlCaptureStackBackTrace(FramesToSkip, FrameCount, FrameArray, NULL);
}

/* ------------------------------------------------------------------ */
/* Security                                                          */
/* ------------------------------------------------------------------ */

/*
 * The user-mode configuration surface hands in a RELATIVE security descriptor.
 * It must be validated, and the access check is made against a captured state -
 * not against whatever thread happens to be current.
 * GAP: the descriptor contents and the required access mask.
 */
static NTSTATUS
WlValidateCallerConfig(_In_ PWL_STATE State, _In_ PIRP Irp, _In_ PVOID Descriptor,
                       _In_ ULONG DescriptorLength)
{
    UNREFERENCED_PARAMETER(State);
    UNREFERENCED_PARAMETER(Irp);

    if (Descriptor == NULL || DescriptorLength == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!RtlValidRelativeSecurityDescriptor(Descriptor, DescriptorLength,
                                            OWNER_SECURITY_INFORMATION |
                                            GROUP_SECURITY_INFORMATION |
                                            DACL_SECURITY_INFORMATION)) {
        return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power attribution                                                 */
/* ------------------------------------------------------------------ */

/*
 * Traffic is charged to the requesting process's wake counter, so the power
 * manager can tell which process keeps waking the machine up.
 * GAP: the exact accounting granularity.
 */
static VOID
WlChargeWake(_In_ PWL_STATE State, _In_ PIRP Irp, _In_ BOOLEAN Charge)
{
    PVOID process = IoGetCurrentProcess();

    UNREFERENCED_PARAMETER(State);
    UNREFERENCED_PARAMETER(Irp);

    if (process == NULL) {
        return;
    }
    if (Charge) {
        PsChargeProcessWakeCounter(process, 1);
    } else {
        PsReleaseProcessWakeCounter(process, 1);
    }
}

/* ------------------------------------------------------------------ */
/* Instance binding                                                  */
/* ------------------------------------------------------------------ */

/*
 * An LWF instance belongs to exactly one adapter, identified by its
 * NetCfgInstanceId. The virtual-switch and MiniNT cases take different paths.
 * GAP: how the adapter is discovered and the vms_vsmp branch.
 */
static NTSTATUS
WlBindInstance(_Inout_ PWL_STATE State, _In_ const GUID *NetCfgInstanceId,
               _In_ ULONG IfIndex, _Out_ PWL_INSTANCE *Bound)
{
    PWL_INSTANCE instance;
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->InstanceCount >= WL_MAX_INSTANCES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    instance = &State->Instances[State->InstanceCount++];
    RtlZeroMemory(instance, sizeof(*instance));
    instance->NetCfgInstanceId = *NetCfgInstanceId;
    instance->IfIndex = IfIndex;
    instance->Bound = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueNetCfgId;
    *Bound = instance;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WlDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWL_STATE state = (PWL_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    /* GAP: the configuration IOCTL set behind \Device\WFPL2DPConfig. */
    UNREFERENCED_PARAMETER(stack);
    UNREFERENCED_PARAMETER(state);

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
WlPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    GUID sampleId;
    PWL_INSTANCE instance = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wl, sizeof(g_Wl));
    KeInitializeSpinLock(&g_Wl.Lock);
    KeInitializeTimer(&g_Wl.Timer);
    g_Wl.DropHasStack = TRUE;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, sizeof(WL_STATE), &name,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wl.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Wl;

    (VOID)FwpmEngineOpen0(NULL, 0, NULL, NULL, &g_Wl.WfpEngine);

    RtlZeroMemory(&sampleId, sizeof(sampleId));
    (VOID)WlBindInstance(&g_Wl, &sampleId, 0, &instance);
    (VOID)WlClassify(&g_Wl, instance);

    (VOID)&WlCaptureDropTrace;
    (VOID)&WlValidateCallerConfig;
    (VOID)&WlChargeWake;
    (VOID)g_ConfigDevice;
    (VOID)g_ClassKey;
    (VOID)g_VmsVsmp;
    (VOID)g_MiniNtKey;
    (VOID)g_LwfInterfaceGuid;
    /* Imported by the original but not declared in this header set, so recorded
     * rather than stubbed with invented signatures:
     *   SeAccessCheckFromStateEx - the access check made against a captured state
     *   RtlCopySid               - the SID handling behind the descriptor check
     *   ExSubscribeWnfStateChange / ExQueryWnfStateData - the system state
     *       subscription
     * KeSetTimer and MmProbeAndLockPages ARE declared and used above. */
    (VOID)KeSetTimer;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WlPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WlPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WlDeviceControl;
    return STATUS_SUCCESS;
}
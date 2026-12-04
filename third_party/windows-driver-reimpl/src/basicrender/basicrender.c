/*
 * basicrender.c — Clean-room C reimplementation of Microsoft's basicrender.sys
 *                  ("Microsoft Basic Render Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Basic Render Driver"; two DLLs - ntoskrnl and HAL.
 * 2. It is the kernel entry point for WARP, the Windows Advanced Rasterization Platform:
 *    Microsoft's software rasteriser. When no usable GPU exists - a virtual machine, a
 *    remote session, or right after a graphics driver reset - Direct3D drawing is done on
 *    the CPU instead. WarpSupportHybridDiscrete and WarpOverrideWDDMVersion in the string
 *    table name WARP outright.
 * 3. \Device\DxgKrnl shows how it plugs in: it registers with the DXGI kernel as a DISPLAY
 *    ADAPTER. In other words it impersonates a GPU whose execution units happen to be CPU
 *    cores. This is the same trick this project has now seen three times - swenum
 *    impersonates a bus, tsusbhub impersonates a USB hub, basicrender impersonates an
 *    adapter - and the reason is always the same: a software entity that looks like
 *    hardware lets every layer above work unmodified.
 * 4. TdrDelay being present is informative. TDR, timeout detection and recovery, applies
 *    even when the renderer is the CPU, because the recovery mechanism belongs to dxgkrnl
 *    and not to any GPU driver. A WARP shader stuck in a loop is still a hang.
 * 5. The value of the driver is a guarantee: graphics always work. Even with every GPU
 *    driver broken, the desktop still draws - only slowly.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The rasterisation itself, which is a very large piece of software.
 *  - The adapter interface details with dxgkrnl.
 *  - Which WDDM versions are covered.
 *  - Node and engine scheduling.
 *  - The performance degradation policy.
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

#define BR_POOL_TAG 0x72627262u   /* 'brbr' */
#define BR_MAX_NODES 4

/* Observed strings. */
static const WCHAR g_DxgDeviceName[] = L"\\Device\\DxgKrnl";
static const WCHAR g_GraphicsDriversKey[] = L"GraphicsDrivers";
static const WCHAR g_DxgServiceKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKrnl";
static const WCHAR g_ValueTdrDelay[] = L"TdrDelay";
static const WCHAR g_ValueWarpHybrid[] = L"WarpSupportHybridDiscrete";
static const WCHAR g_ValueWarpWddm[] = L"WarpOverrideWDDMVersion";
static const WCHAR g_NodeFormat[] = L"3DNode%02X";

/* A WDDM node: an engine that executes command buffers. */
typedef enum _BR_ENGINE {
    BrEngine3D = 0,
    BrEngineCopy,
    BrEngineVideoDecode
} BR_ENGINE;

typedef struct _BR_NODE {
    ULONG       NodeOrdinal;
    BR_ENGINE   Engine;
    ULONG       CommandsExecuted;
    ULONG64     BusyTicks;
    BOOLEAN     Active;
} BR_NODE, *PBR_NODE;

typedef struct _BR_ADAPTER {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  DxgDevice;
    KSPIN_LOCK      Lock;
    BR_NODE         Nodes[BR_MAX_NODES];
    ULONG           NodeCount;
    ULONG           TdrDelaySeconds;
    ULONG           TdrRecoveries;
    ULONG           FramesRendered;
    BOOLEAN         WddmVersionOverridden;
    BOOLEAN         HybridDiscreteSupported;
    EX_RUNDOWN_REF  Rundown;
} BR_ADAPTER, *PBR_ADAPTER;

static BR_ADAPTER g_Br;

/* ------------------------------------------------------------------ */
/* Nodes                                                             */
/* ------------------------------------------------------------------ */

/*
 * Each engine becomes a WDDM node, and the naming is "3DNode%02X". A software adapter still
 * has to present the same node model as a real one, because the scheduler above knows
 * nothing about how the work is done.
 */
static NTSTATUS
BrAddNode(_Inout_ PBR_ADAPTER State, _In_ ULONG Ordinal, _In_ BR_ENGINE Engine)
{
    KIRQL irql;
    PBR_NODE node;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->NodeCount >= BR_MAX_NODES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    node = &State->Nodes[State->NodeCount++];
    RtlZeroMemory(node, sizeof(*node));
    node->NodeOrdinal = Ordinal;
    node->Engine = Engine;
    node->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_NodeFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Submission                                                        */
/* ------------------------------------------------------------------ */

/*
 * A command buffer is walked on the CPU. The pipeline shape is the same as a GPU's - vertex
 * processing, rasterisation, pixel processing - which is what makes the software renderer
 * a drop-in replacement rather than a separate code path.
 * GAP: the command stream format and the actual rasterisation.
 */
static NTSTATUS
BrSubmit(_Inout_ PBR_ADAPTER State, _In_ ULONG NodeOrdinal, _In_ ULONG CommandCount)
{
    ULONG i;

    for (i = 0; i < State->NodeCount; i++) {
        PBR_NODE node = &State->Nodes[i];

        if (node->NodeOrdinal != NodeOrdinal || !node->Active) {
            continue;
        }
        /* GAP: interpret the command buffer: vertices, primitives, pixels. */
        node->CommandsExecuted += CommandCount;
        node->BusyTicks += CommandCount;
        State->FramesRendered++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* TDR                                                               */
/* ------------------------------------------------------------------ */

/*
 * TDR applies here even though there is no GPU: a software shader stuck in a loop hangs the
 * machine just as effectively, and the recovery belongs to dxgkrnl rather than to the
 * driver. That is why TdrDelay is read from the DXGKrnl key rather than from this one.
 */
static BOOLEAN
BrCheckTimeout(_Inout_ PBR_ADAPTER State, _In_ PBR_NODE Node, _In_ ULONG ElapsedSeconds)
{
    if (ElapsedSeconds <= State->TdrDelaySeconds) {
        return FALSE;
    }

    State->TdrRecoveries++;
    Node->Active = FALSE;               /* GAP: reset and re-arm the node */
    (VOID)g_ValueTdrDelay;
    (VOID)g_DxgServiceKey;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BrPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Br, sizeof(g_Br));
    KeInitializeSpinLock(&g_Br.Lock);
    ExInitializeRundownProtection(&g_Br.Rundown);
    g_Br.TdrDelaySeconds = 2;           /* the usual default */

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* FILE_DEVICE_VIDEO */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Br.Self = deviceObject;

    (VOID)BrAddNode(&g_Br, 0, BrEngine3D);
    (VOID)BrAddNode(&g_Br, 1, BrEngineCopy);
    (VOID)BrSubmit(&g_Br, 0, 64);
    (VOID)BrCheckTimeout(&g_Br, &g_Br.Nodes[0], 1);

    (VOID)g_DxgDeviceName;
    (VOID)g_GraphicsDriversKey;
    (VOID)g_ValueWarpHybrid;
    (VOID)g_ValueWarpWddm;
    /* Registration with dxgkrnl is a GAP: the DDI is not in this header set, so the
     * adapter registration is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BrPassThrough;
    return STATUS_SUCCESS;
}
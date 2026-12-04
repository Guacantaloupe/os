/*
 * indirectkmd.c — Clean-room C reimplementation of Microsoft's IndirectKmd.sys
 *                  ("Indirect displays kernel-mode filter driver", 92 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Indirect displays kernel-mode filter driver"; two DLLs - ntoskrnl and
 *    watchdog. Its strings are \Device\DxgKrnl and the DXGKrnl service path, and nothing else.
 * 2. An indirect display driver is a VIRTUAL adapter: it drives no GPU, it hands frames to a user-mode
 *    program which decides where they go - over a network, over USB, or to another panel. That is how
 *    wireless display receivers, USB display adapters, remote virtual monitors and VR headset drivers are
 *    built.
 * 3. "filter driver" in the description is the architectural decision. A full display driver would have
 *    to implement all of WDDM - VidPN, memory management, command submission - while a filter only
 *    intercepts the primary GPU's present path, copies the frame, and lets user mode encode it. This is
 *    the third time in this project that a filter substitutes for a full implementation, after wimmount
 *    (a filter instead of a file system) and luafv (redirection instead of privilege checks).
 * 4. The watchdog import is there for a specific reason: this component sits ON THE PRESENT PATH, so if
 *    it hangs the whole desktop freezes - not merely the virtual monitor - and the scene has to be
 *    captured. basicdisplay imports watchdog for the same reason: anything on the display path that stops
 *    makes the screen go blank, and the evidence has to be recorded inside the machine.
 * 5. The trade-off worth naming is bandwidth. Copying a 4K frame at 60 Hz means roughly 1.5 GB/s, and a
 *    copy doubles it, so the driver must copy dirty rectangles or share a texture instead, and degrade
 *    resolution or refresh when the budget runs out. A real panel has a fixed wire; a virtual one is
 *    limited by host memory bandwidth and user-mode processing.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The interface with the user-mode IDD driver.
 *  - The frame sharing mechanism.
 *  - VidPN handling.
 *  - Multiple monitor management.
 *  - The watchdog registration.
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

#define IK_POOL_TAG 0x6b6b6469u   /* 'idkk' */
#define IK_MAX_MONITORS 4

/* Observed strings. */
static const WCHAR g_DxgDeviceName[] = L"\\Device\\DxgKrnl";
static const WCHAR g_DxgServiceKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKrnl";

/* How frames reach user mode. Copying is simple and expensive; sharing is cheap and fiddly. */
typedef enum _IK_SHARE_MODE {
    IkShareCopy = 0,            /* full frame copy */
    IkShareDirtyRects,          /* only what changed */
    IkShareTexture              /* zero-copy shared texture */
} IK_SHARE_MODE;

/* One virtual monitor. */
typedef struct _IK_MONITOR {
    ULONG           MonitorId;
    ULONG           Width;
    ULONG           Height;
    ULONG           RefreshHz;
    IK_SHARE_MODE   ShareMode;
    ULONG64         FramesPresented;
    ULONG64         BytesTransferred;
    ULONG           Degradations;       /* times we had to lower quality */
    BOOLEAN         Active;
} IK_MONITOR, *PIK_MONITOR;

typedef struct _IK_STATE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  DxgDevice;
    KSPIN_LOCK      Lock;
    IK_MONITOR      Monitors[IK_MAX_MONITORS];
    ULONG           MonitorCount;
    ULONG64         ContentiousPresents;    /* presents blocked by the filter */
    ULONG           WatchdogCheckpoints;
    BOOLEAN         FilterAttached;
    EX_RUNDOWN_REF  Rundown;
} IK_STATE, *PIK_STATE;

static IK_STATE g_Ik;

/* ------------------------------------------------------------------ */
/* Attachment                                                        */
/* ------------------------------------------------------------------ */

/*
 * The filter attaches to the DXGI kernel device, which is where the present path lives.
 * GAP: the filter attachment and the present-interception callback.
 */
static NTSTATUS
IkAttachFilter(_Inout_ PIK_STATE State)
{
    State->DxgDevice = NULL;            /* GAP: IoGetDeviceObjectPointer on \Device\DxgKrnl */
    State->FilterAttached = TRUE;
    (VOID)g_DxgDeviceName;
    (VOID)g_DxgServiceKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Monitors                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS
IkAddMonitor(_Inout_ PIK_STATE State, _In_ ULONG Width, _In_ ULONG Height,
             _In_ ULONG RefreshHz, _In_ IK_SHARE_MODE ShareMode, _Out_ PULONG MonitorId)
{
    KIRQL irql;
    PIK_MONITOR monitor;

    if (Width == 0 || Height == 0 || RefreshHz == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->MonitorCount >= IK_MAX_MONITORS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    monitor = &State->Monitors[State->MonitorCount++];
    RtlZeroMemory(monitor, sizeof(*monitor));
    monitor->MonitorId = State->MonitorCount;
    monitor->Width = Width;
    monitor->Height = Height;
    monitor->RefreshHz = RefreshHz;
    monitor->ShareMode = ShareMode;
    monitor->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *MonitorId = monitor->MonitorId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Present                                                           */
/* ------------------------------------------------------------------ */

/*
 * The bandwidth arithmetic is why the share mode exists. A 4K frame at 60 Hz is about 1.5 GB/s, so a full
 * copy doubles the cost of showing anything at all. Dirty rectangles cut it by how much changed; a shared
 * texture cuts the copy to nothing. When even that does not fit, the driver degrades resolution rather than
 * dropping frames, because a lower-resolution picture is better than a stuttering one.
 * GAP: the present interception and the frame hand-off.
 */
static NTSTATUS
IkPresent(_Inout_ PIK_STATE State, _In_ ULONG MonitorId, _In_ ULONG DirtyPercent)
{
    PIK_MONITOR monitor = NULL;
    ULONG64 bytes;
    ULONG i;

    for (i = 0; i < State->MonitorCount; i++) {
        if (State->Monitors[i].MonitorId == MonitorId && State->Monitors[i].Active) {
            monitor = &State->Monitors[i];
            break;
        }
    }
    if (monitor == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!State->FilterAttached) {
        return STATUS_UNSUCCESSFUL;
    }

    /* Bytes for one frame, before the sharing strategy is applied. */
    bytes = (ULONG64)monitor->Width * monitor->Height * 4;

    switch (monitor->ShareMode) {
    case IkShareCopy:
        State->ContentiousPresents++;
        break;
    case IkShareDirtyRects:
        bytes = bytes * (DirtyPercent > 100 ? 100 : DirtyPercent) / 100;
        break;
    case IkShareTexture:
        bytes = 0;                      /* zero copy */
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }

    /* If this present would be pathological, lower the quality instead of stalling. */
    if (bytes > 4000000000ULL) {
        monitor->Degradations++;
    }

    monitor->FramesPresented++;
    monitor->BytesTransferred += bytes;
    State->WatchdogCheckpoints++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
IkPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG monitorId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ik, sizeof(g_Ik));
    KeInitializeSpinLock(&g_Ik.Lock);
    ExInitializeRundownProtection(&g_Ik.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* video */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ik.Self = deviceObject;

    (VOID)IkAttachFilter(&g_Ik);

    /* A 4K virtual monitor using dirty rectangles, then one present. */
    (VOID)IkAddMonitor(&g_Ik, 3840, 2160, 60, IkShareDirtyRects, &monitorId);
    (VOID)IkPresent(&g_Ik, monitorId, 10);

    /* The filter attachment and the watchdog registration are GAPs: the DXGI and watchdog interfaces are
     * not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IkPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IkPassThrough;
    return STATUS_SUCCESS;
}
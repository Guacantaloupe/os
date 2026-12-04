/*
 * msixpackagingtoolmonitor.c — Clean-room C reimplementation of Microsoft's
 *                              MsixPackagingToolMonitor.sys
 *                              ("Msix Packaging Tool Monitoring")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Msix Packaging Tool Monitoring"; the string table
 *    carries Instances / DefaultInstance / Altitude 385410, which is the INF
 *    signature of a MINIFILTER, plus \MsixPackagingToolModDrvPort for its
 *    communication port, \Device\MsixPackagingToolMonitor and \DosDevices\VE-UM.
 * 2. Mechanism:
 *      CcPurgeCacheSection  - after touching a file the filter must invalidate
 *                             the cached section, or readers keep stale data.
 *      ZwOpenFile           - it opens files itself, i.e. below the filter
 *                             stack, rather than going through it.
 *      PsSetCreateProcessNotifyRoutine
 *                           - it tracks the packaging process tree and records
 *                             which processes belong to a session.
 *      ExInitializeResourceLite / ExReleaseResourceLite
 *                           - the session table is guarded by a reader/writer
 *                             lock (frequent readers, rare updates).
 * Evidence: ../../analysis/msixpackagingtoolmonitor_analysis.md
 *
 * Documented gaps (marked inline):
 *  - The minifilter callback set and which altitudes it intercepts.
 *  - The communication port message format.
 *  - The session table layout and the process-ownership rule.
 *  - When CcPurgeCacheSection is triggered.
 *  - What the VE-UM link is for (the user-mode server).
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI BOOLEAN NTAPI CcPurgeCacheSection(_In_opt_ PVOID SectionObjectPointer,
                                                _In_opt_ PLARGE_INTEGER FileOffset,
                                                _In_ ULONG Length,
                                                _In_ BOOLEAN UninitializeCacheMaps);

#define MX_POOL_TAG 0x5078734du   /* 'MsxP' */
#define MX_MAX_SESSIONS 32

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\MsixPackagingToolMonitor";
static const WCHAR g_LinkName[] = L"\\DosDevices\\VE-UM";
static const WCHAR g_PortName[] = L"\\MsixPackagingToolModDrvPort";
static const WCHAR g_InstanceKey[] = L"DefaultInstance";
static const WCHAR g_Altitude[] = L"385410";

/* Minifilter altitude, as declared in the INF. */
#define MX_ALTITUDE "385410"

typedef struct _MX_SESSION {
    HANDLE  ProcessId;
    ULONG   FileCount;
    BOOLEAN Active;
} MX_SESSION, *PMX_SESSION;

typedef struct _MX_STATE {
    PDEVICE_OBJECT  Self;
    ERESOURCE       SessionLock;        /* readers win, updates are rare */
    MX_SESSION      Sessions[MX_MAX_SESSIONS];
    UNICODE_STRING  DeviceName;
    UNICODE_STRING  LinkName;
    BOOLEAN         NotifyRegistered;
} MX_STATE, *PMX_STATE;

static MX_STATE g_Mx;

/* ------------------------------------------------------------------ */
/* Session table                                                      */
/* ------------------------------------------------------------------ */

static NTSTATUS
MxAddSession(_Inout_ PMX_STATE State, _In_ HANDLE ProcessId)
{
    ULONG i;
    NTSTATUS status = STATUS_INSUFFICIENT_RESOURCES;

    ExAcquireResourceExclusiveLite(&State->SessionLock, TRUE);
    for (i = 0; i < MX_MAX_SESSIONS; i++) {
        if (!State->Sessions[i].Active) {
            State->Sessions[i].ProcessId = ProcessId;
            State->Sessions[i].FileCount = 0;
            State->Sessions[i].Active = TRUE;
            status = STATUS_SUCCESS;
            break;
        }
    }
    ExReleaseResourceLite(&State->SessionLock);
    return status;
}

static BOOLEAN
MxIsSessionProcess(_Inout_ PMX_STATE State, _In_ HANDLE ProcessId)
{
    BOOLEAN found = FALSE;
    ULONG i;

    ExAcquireResourceSharedLite(&State->SessionLock, TRUE);
    for (i = 0; i < MX_MAX_SESSIONS; i++) {
        if (State->Sessions[i].Active && State->Sessions[i].ProcessId == ProcessId) {
            found = TRUE;
            break;
        }
    }
    ExReleaseResourceLite(&State->SessionLock);
    return found;
}

/* ------------------------------------------------------------------ */
/* Cache invalidation                                                 */
/* ------------------------------------------------------------------ */

/*
 * After the filter changes a file it must drop the cached section, otherwise
 * readers keep seeing the old contents. This is why CcPurgeCacheSection is
 * imported by a file-system filter.
 * GAP: the trigger condition (which operation, which file).
 */
static VOID
MxInvalidateFileCache(_In_ PFILE_OBJECT FileObject)
{
    if (FileObject == NULL) {
        return;
    }
    (VOID)CcPurgeCacheSection(NULL, NULL, 0, FALSE);
    UNREFERENCED_PARAMETER(FileObject);
}

/* ------------------------------------------------------------------ */
/* Process notification                                               */
/* ------------------------------------------------------------------ */

/* GAP: the process-ownership rule (image name, parent, or explicit command). */
static VOID NTAPI
MxProcessNotify(_In_ HANDLE ParentId, _In_ HANDLE ProcessId, _In_ BOOLEAN Create)
{
    UNREFERENCED_PARAMETER(ParentId);

    if (Create) {
        (VOID)MxAddSession(&g_Mx, ProcessId);
    } else {
        ULONG i;

        ExAcquireResourceExclusiveLite(&g_Mx.SessionLock, TRUE);
        for (i = 0; i < MX_MAX_SESSIONS; i++) {
            if (g_Mx.Sessions[i].Active && g_Mx.Sessions[i].ProcessId == ProcessId) {
                g_Mx.Sessions[i].Active = FALSE;
                break;
            }
        }
        ExReleaseResourceLite(&g_Mx.SessionLock);
    }
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MxDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mx, sizeof(g_Mx));
    RtlInitUnicodeString(&g_Mx.DeviceName, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&g_Mx.LinkName, (PWSTR)g_LinkName);
    (VOID)ExInitializeResourceLite(&g_Mx.SessionLock);

    status = IoCreateDevice(DriverObject, 0, &g_Mx.DeviceName,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        ExDeleteResourceLite(&g_Mx.SessionLock);
        return status;
    }
    g_Mx.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&g_Mx.LinkName, &g_Mx.DeviceName);

    status = PsSetCreateProcessNotifyRoutine((PVOID)&MxProcessNotify, FALSE);
    if (NT_SUCCESS(status)) {
        g_Mx.NotifyRegistered = TRUE;
    }

    /* GAP: FltRegisterFilter at altitude MX_ALTITUDE and the communication port
     * named g_PortName; the shipped DDK headers carry no fltmgr interface, so
     * only the non-filter parts are reproduced. */
    (VOID)g_PortName;
    (VOID)g_InstanceKey;
    (VOID)g_Altitude;
    (VOID)MX_ALTITUDE;
    (VOID)&MxIsSessionProcess;
    (VOID)&MxInvalidateFileCache;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MxDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MxDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = MxDispatch;
    return STATUS_SUCCESS;
}
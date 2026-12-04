/*
 * wdainisdrv.c - clean-room reimplementation of WdAiNisDrv.sys behavioral contract
 *
 * Microsoft Defender Network inspection driver for AI (WFP connection redirect
 * callout skeleton). Written from black-box analysis only
 * (see analysis/wdainisdrv_analysis.md). No Microsoft code reproduced.
 * Unsigned reimplementation cannot load on DSE-enabled systems.
 *
 * Implemented (observed contract):
 *   - DriverEntry chain: version/SafeBoot gates, dynamic routine resolution,
 *     secure device + SDDL, symlink SD sync, monitor start (worker thread +
 *     IP address change notify), WFP callout registration (redirect handle),
 *     stage bytes.
 *   - MJ_CREATE/MJ_CLOSE gating, MJ_DEVICE_CONTROL with observed IOCTLs
 *     0x8000A000/0x8000A004/0x8000A008/0x8000A00C/0x8000A010, rundown
 *     protection around configuration.
 *   - Symmetric unregistration/cleanup paths.
 *
 * GAP stubs: classify/notify/flowDelete bodies, config protocol handlers,
 * worker thread body, registry class-key processing.
 */
#include <ntddk.h>
#include <wdm.h>

/* ---- fwpkclnt (declared manually; not in MinGW DDK headers) ---- */
typedef struct _FWPS_CALLOUT2_ {
    GUID calloutKey;
    UINT32 flags;
    PUCHAR classifyFn;
    PUCHAR notifyFn;
    PUCHAR flowDeleteFn;
} FWPS_CALLOUT2_;
extern NTSTATUS FwpsRedirectHandleCreate0(const GUID *, void *, HANDLE *);
extern NTSTATUS FwpsRedirectHandleDestroy0(HANDLE);
extern NTSTATUS FwpsCalloutRegister3(PDEVICE_OBJECT, const FWPS_CALLOUT2_ *, void *);
extern NTSTATUS FwpsCalloutUnregisterByKey0(PDEVICE_OBJECT, const GUID *);
extern NTSTATUS FwpsAcquireClassifyHandle0(void *, UINT64, UINT64 *);
extern NTSTATUS FwpsAcquireWritableLayerDataPointer0(UINT64, UINT64, UINT32, void **, UINT64 *);
extern NTSTATUS FwpsApplyModifiedLayerData0(UINT64, void *, UINT32);
extern NTSTATUS FwpsReleaseClassifyHandle0(UINT64);
extern NTSTATUS FwpsQueryConnectionRedirectState0(UINT64, HANDLE, UINT32 *);

/* ---- NETIO (declared manually) ---- */
extern NTSTATUS NotifyUnicastIpAddressChange(USHORT, void *, void *, void *);
extern NTSTATUS CancelMibChangeNotify2(void *);
extern NTSTATUS GetUnicastIpAddressTable(USHORT, void *, ULONG, void *);
extern void FreeMibTable(void *);
extern NTSTATUS GetIfEntry2(void *);

/* ---- ntoskrnl APIs missing from MinGW DDK headers ---- */
extern NTSYSAPI PULONG InitSafeBootMode;
extern NTSYSAPI NTSTATUS NTAPI ZwOpenSymbolicLinkObject(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
extern NTSYSAPI NTSTATUS NTAPI ZwSetSecurityObject(HANDLE, ULONG, PSECURITY_DESCRIPTOR);

/* ---- FLTMGR push locks + misc APIs (missing from MinGW DDK headers) ---- */
#ifndef EX_PUSH_LOCK
#define EX_PUSH_LOCK ULONG_PTR
#define PEX_PUSH_LOCK PULONG_PTR
#endif
extern void __fastcall FltInitializePushLock(PEX_PUSH_LOCK);
extern void __fastcall FltDeletePushLock(PEX_PUSH_LOCK);
extern void __fastcall FltAcquirePushLockExclusiveEx(PEX_PUSH_LOCK, ULONG);
extern void __fastcall FltReleasePushLockEx(PEX_PUSH_LOCK, ULONG);
extern void __fastcall ExAcquirePushLockExclusiveEx(PEX_PUSH_LOCK, ULONG);
extern void __fastcall ExReleasePushLockExclusiveEx(PEX_PUSH_LOCK, ULONG);
extern NTSYSAPI NTSTATUS NTAPI ZwWaitForSingleObject(HANDLE, BOOLEAN, PLARGE_INTEGER);

/* ---- dynamic (MmGetSystemRoutineAddress) ---- */
typedef NTSTATUS (__fastcall *IO_CREATE_DEVICE_SECURE)(PDRIVER_OBJECT, ULONG, PUNICODE_STRING,
                                                       ULONG, ULONG, BOOLEAN, PCWSTR, LPCGUID,
                                                       PDEVICE_OBJECT *);
static IO_CREATE_DEVICE_SECURE pIoCreateDeviceSecure;
typedef PVOID (__fastcall *EX_ALLOCATE_POOL2)(ULONG64, SIZE_T, ULONG);
static EX_ALLOCATE_POOL2 pExAllocatePool2;

/* ---- observed GUIDs (rdata 0x37c0/0x37d0/0x37f0) ---- */
static const GUID g_CalloutGuid1  = { 0x32405831, 0x70b3, 0x4867, { 0xac, 0x4a, 0xdc, 0x64, 0x01, 0x5c, 0x6d, 0x2b } };
static const GUID g_CalloutGuid2  = { 0x0aa445db, 0x9b8c, 0x4c78, { 0x9c, 0xfd, 0x9f, 0x70, 0x32, 0x5f, 0x34, 0xb6 } };
static const GUID g_RedirectLayer = { 0x8fc075c9, 0xd427, 0x4042, { 0xa8, 0x3d, 0x70, 0x00, 0x67, 0x65, 0x4a, 0xa0 } };

/* device class GUID for IoCreateDeviceSecure (observed via registry class key
 * processing; exact value belongs to the driver's class key, GAP - reuse
 * a stable locally-generated GUID in the reimplementation) */
static const GUID g_DeviceClassGuid = { 0x32405831, 0x70b3, 0x4867, { 0xac, 0x4a, 0xdc, 0x64, 0x01, 0x5c, 0x6d, 0x2b } };

/* observed SDDL (rdata 0x2c90) */
static const WCHAR g_Sddl[] = L"D:P(A;;GR;;;SY)(A;;GA;;;BA)(A;;GA;;;S-1-5-80-1913148863-3492339771-4165695881-2087618961-4109116736)S:P(TL;;0x80;;;S-1-19-512-1536)";

/* pool tags observed in .text (RpEt / RpIt) */
static const ULONG TAG_RP_ET = 0x74457052; /* 'RpEt' */
static const ULONG TAG_RP_IT = 0x74495052; /* 'RpIt' */

/* ---- globals mirroring observed layout ---- */
static PDRIVER_OBJECT g_DriverObject;
static PDEVICE_OBJECT g_DeviceObject;
static HANDLE g_RedirectHandle;
static HANDLE g_ThreadHandle;
static void *g_IpNotifyHandle;          /* 0x5358 */
static EX_PUSH_LOCK g_TableLock;        /* 0x5480 */
static RTL_AVL_TABLE g_RedirectTable;   /* 0x52f0 */
static KEVENT g_ThreadStartEvent;       /* 0x52c0 */
static EX_RUNDOWN_REF g_ConfigRundown;  /* 0x53e8 */
static volatile LONG g_InspectionEnabled; /* 0x53e0 */
static BOOLEAN g_StageDevice;           /* 0x53f0 */
static BOOLEAN g_StageMonitor;          /* 0x53f1 */
static BOOLEAN g_StageWfp;              /* 0x53f2 */
static ULONG g_VersionConst;            /* 0x52bc */

/* AVL table callbacks (observed 0x1780/0x17a0/0x1810) */
static RTL_GENERIC_COMPARE_RESULTS NTAPI AvlCompare(PRTL_AVL_TABLE table, PVOID a, PVOID b)
{
    (void)table; (void)a; (void)b;
    return GenericEqual; /* GAP: start-key ordering */
}
static PVOID NTAPI AvlAlloc(PRTL_AVL_TABLE table, CLONG size)
{
    (void)table;
    return ExAllocatePoolWithTag(NonPagedPoolNx, size, TAG_RP_ET);
}
static VOID NTAPI AvlFree(PRTL_AVL_TABLE table, PVOID buffer)
{
    (void)table;
    ExFreePoolWithTag(buffer, TAG_RP_ET);
}

/* ---- forward decls ---- */
static NTSTATUS WdStartMonitor(void);
static NTSTATUS WdRegisterCallouts(void);
static void WdUnregisterCallouts(void);
static void WdStopMonitor(void);
static void NTAPI WdUnload(PDRIVER_OBJECT);
static NTSTATUS NTAPI WdCreateClose(PDEVICE_OBJECT, PIRP);
static NTSTATUS NTAPI WdDeviceControl(PDEVICE_OBJECT, PIRP);
static void WdWorkerThread(PVOID);
static void NTAPI WdIpAddressChangeCallback(PVOID, PVOID);

/* classify/notify/flowDelete stubs (GAP bodies) */
static NTSTATUS WdCalloutNotify(UINT16, void *, void *, void *, void *);
static void WdClassify(void *, UINT16, void *, void *, UINT16, ULONG, void *, void *,
                       void *, void *, void *, void *);
static void WdFlowDelete(UINT16, void *, void *, UINT64, void *, void *);

/* ------------------------------------------------------------------ */
static void WdResolveDynamicRoutines(void)
{
    UNICODE_STRING name;

    RtlInitUnicodeString(&name, L"IoCreateDeviceSecure");
    pIoCreateDeviceSecure = (IO_CREATE_DEVICE_SECURE)MmGetSystemRoutineAddress(&name);
    RtlInitUnicodeString(&name, L"ExAllocatePool2");
    pExAllocatePool2 = (EX_ALLOCATE_POOL2)MmGetSystemRoutineAddress(&name);
}

/* secure device creation (observed 0xb47c/0x708c; helper internals GAP) */
static NTSTATUS WdCreateSecureDevice(void)
{
    static const WCHAR deviceName[] = L"\\Device\\WdAiNisDrv";
    static const WCHAR symLink[] = L"\\??\\WdAiNisDrv";
    UNICODE_STRING uDeviceName, uSymLink;
    PSECURITY_DESCRIPTOR sd = NULL;
    NTSTATUS status;

    RtlInitUnicodeString(&uDeviceName, deviceName);
    RtlInitUnicodeString(&uSymLink, symLink);

    /* observed characteristics 0x8000, DeviceType 0x100, SDDL string */
    if (pIoCreateDeviceSecure != NULL) {
        status = pIoCreateDeviceSecure(g_DriverObject,
                                       0,
                                       &uDeviceName,
                                       0x100,
                                       0x8000,
                                       FALSE,
                                       g_Sddl,
                                       &g_DeviceClassGuid,
                                       &g_DeviceObject);
    } else {
        status = IoCreateDevice(g_DriverObject, 0, &uDeviceName, 0x100, 0x8000,
                                FALSE, &g_DeviceObject);
    }
    if (!NT_SUCCESS(status)) {
        g_DeviceObject = NULL;
        return status;
    }

    status = IoCreateSymbolicLink(&uSymLink, &uDeviceName);
    if (!NT_SUCCESS(status))
        goto fail;

    /* 0xb648: copy device SD onto the symlink object (observed) */
    {
        BOOLEAN allocated = FALSE;
        HANDLE linkHandle = NULL;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;

        (void)iosb;
        if (NT_SUCCESS(ObGetObjectSecurity(g_DeviceObject, &sd, &allocated))) {
            InitializeObjectAttributes(&oa, &uSymLink, OBJ_KERNEL_HANDLE, NULL, NULL);
            if (NT_SUCCESS(ZwOpenSymbolicLinkObject(&linkHandle, 0x1f0000, &oa))) {
                ZwSetSecurityObject(linkHandle, 4 /* DACL_SECURITY_INFORMATION */, sd);
                ZwClose(linkHandle);
            }
            ObReleaseObjectSecurity(sd, allocated);
        }
    }

    g_DriverObject->MajorFunction[IRP_MJ_CREATE] = WdCreateClose;
    g_DriverObject->MajorFunction[IRP_MJ_CLOSE] = WdCreateClose;
    g_DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WdDeviceControl;
    g_DeviceObject->Flags &= ~0x80 /* DO_EXCLUSIVE (observed btrl $7) */;
    return STATUS_SUCCESS;

fail:
    IoDeleteSymbolicLink(&uSymLink);
    if (g_DeviceObject != NULL) {
        IoDeleteDevice(g_DeviceObject);
        g_DeviceObject = NULL;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* monitor start (observed 0xb090) */
static NTSTATUS WdStartMonitor(void)
{
    NTSTATUS status;

    FltInitializePushLock(&g_TableLock);
    RtlInitializeGenericTableAvl(&g_RedirectTable, AvlCompare, AvlAlloc, AvlFree, NULL);
    KeInitializeEvent(&g_ThreadStartEvent, SynchronizationEvent, FALSE);

    status = PsCreateSystemThread(&g_ThreadHandle, 0x1fffff, NULL, NULL, NULL,
                                  (PKSTART_ROUTINE)WdWorkerThread, NULL);
    if (!NT_SUCCESS(status)) {
        g_ThreadHandle = NULL;
        return status;
    }

    status = NotifyUnicastIpAddressChange(0 /* AF_UNSPEC */, WdIpAddressChangeCallback,
                                          NULL, &g_IpNotifyHandle);
    if (!NT_SUCCESS(status)) {
        g_IpNotifyHandle = NULL;
        goto fail;
    }

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&g_TableLock, 0);
    KeSetEvent(&g_ThreadStartEvent, 0, FALSE);
    ExReleasePushLockExclusiveEx(&g_TableLock, 0);
    KeLeaveCriticalRegion();

    ZwWaitForSingleObject(g_ThreadHandle, FALSE, NULL);
    ZwClose(g_ThreadHandle);
    g_ThreadHandle = NULL;
    return STATUS_SUCCESS;

fail:
    if (g_IpNotifyHandle != NULL) {
        CancelMibChangeNotify2(g_IpNotifyHandle);
        g_IpNotifyHandle = NULL;
    }
    if (g_ThreadHandle != NULL) {
        ZwWaitForSingleObject(g_ThreadHandle, FALSE, NULL);
        ZwClose(g_ThreadHandle);
        g_ThreadHandle = NULL;
    }
    FltDeletePushLock(&g_TableLock);
    return status;
}

static void WdStopMonitor(void)
{
    if (g_IpNotifyHandle != NULL) {
        CancelMibChangeNotify2(g_IpNotifyHandle);
        g_IpNotifyHandle = NULL;
    }
    if (g_ThreadHandle != NULL) {
        ZwWaitForSingleObject(g_ThreadHandle, FALSE, NULL);
        ZwClose(g_ThreadHandle);
        g_ThreadHandle = NULL;
    }
    FltDeletePushLock(&g_TableLock);
}

/* worker thread body GAP: waits on g_ThreadStartEvent + IP table refresh loop
 * (GetUnicastIpAddressTable/FreeMibTable/GetIfEntry2), redirect table aging. */
static void WdWorkerThread(PVOID context)
{
    (void)context;
    KeWaitForSingleObject(&g_ThreadStartEvent, Executive, KernelMode, FALSE, NULL);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static void NTAPI WdIpAddressChangeCallback(PVOID context, PVOID row)
{
    (void)context; (void)row; /* GAP: refresh interface/address cache */
}

/* ------------------------------------------------------------------ */
/* WFP callouts (observed 0xb2b0) */
static NTSTATUS WdRegisterCallouts(void)
{
    static const GUID *keys[2] = { &g_CalloutGuid1, &g_CalloutGuid2 };
    NTSTATUS status;
    ULONG i, registered = 0;

    status = FwpsRedirectHandleCreate0(&g_RedirectLayer, NULL, &g_RedirectHandle);
    if (!NT_SUCCESS(status)) {
        g_RedirectHandle = NULL;
        return status;
    }

    for (i = 0; i < 2; i++) {
        FWPS_CALLOUT2_ callout;

        RtlZeroMemory(&callout, sizeof(callout));
        callout.calloutKey = *keys[i];
        callout.flags = 0;
        callout.classifyFn = (PUCHAR)WdClassify;
        callout.notifyFn = (PUCHAR)WdCalloutNotify;
        callout.flowDeleteFn = (PUCHAR)WdFlowDelete;

        status = FwpsCalloutRegister3(g_DeviceObject, &callout, NULL);
        if (!NT_SUCCESS(status))
            goto fail;
        registered++;
    }
    return STATUS_SUCCESS;

fail:
    while (registered > 0) {
        registered--;
        FwpsCalloutUnregisterByKey0(g_DeviceObject, keys[registered]);
    }
    FwpsRedirectHandleDestroy0(g_RedirectHandle);
    g_RedirectHandle = NULL;
    return status;
}

static void WdUnregisterCallouts(void)
{
    FwpsCalloutUnregisterByKey0(g_DeviceObject, &g_CalloutGuid1);
    FwpsCalloutUnregisterByKey0(g_DeviceObject, &g_CalloutGuid2);
    if (g_RedirectHandle != NULL) {
        FwpsRedirectHandleDestroy0(g_RedirectHandle);
        g_RedirectHandle = NULL;
    }
}

/* classify/notify/flowDelete stubs: redirect decision + AVL flow table +
 * image name match bodies are GAP. */
static void WdClassify(void *classifyContext, UINT16 layerId, void *inMetaValues,
                       void *layerData, UINT16 filterId, ULONG flowContext,
                       void *classifyOut, void *filter, void *reserved, void *reserved2,
                       void *reserved3, void *reserved4)
{
    (void)classifyContext; (void)layerId; (void)inMetaValues; (void)layerData;
    (void)filterId; (void)flowContext; (void)classifyOut; (void)filter;
    (void)reserved; (void)reserved2; (void)reserved3; (void)reserved4;
}

static NTSTATUS WdCalloutNotify(UINT16 notifyType, void *filterKey, void *filter,
                                void *flowContext, void *flowHandle)
{
    (void)notifyType; (void)filterKey; (void)filter;
    (void)flowContext; (void)flowHandle;
    return STATUS_SUCCESS; /* observed notify 0x20c0 returns 0 */
}

static void WdFlowDelete(UINT16 layerId, void *filterKey, void *flowContext,
                         UINT64 flowHandle, void *classifyContext, void *providerContext)
{
    (void)layerId; (void)filterKey; (void)flowContext; (void)flowHandle;
    (void)classifyContext; (void)providerContext;
}

/* ------------------------------------------------------------------ */
/* dispatch */

/* MJ_CREATE/CLOSE (observed 0x9190): checks OriginalFileObject first byte
 * in {0,2}; precise semantics GAP. */
static NTSTATUS NTAPI WdCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION irpSp = IoGetCurrentIrpStackLocation(Irp);
    PFILE_OBJECT fileObject = irpSp->FileObject;
    NTSTATUS status = STATUS_INVALID_PARAMETER; /* observed 0xC0000010 */
    UCHAR b;

    (void)DeviceObject;
    if (fileObject != NULL) {
        b = *(PUCHAR)fileObject;
        if (b == 0 || b == 2)
            status = STATUS_SUCCESS;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* config handlers (GAP protocols) */
static NTSTATUS WdConfigureMain(PVOID buffer)
{
    (void)buffer; /* GAP: 0x9664 config protocol */
    return STATUS_SUCCESS;
}
static NTSTATUS WdConfigureSub(PVOID buffer, USHORT selector, ULONG length)
{
    (void)buffer; (void)selector; (void)length; /* GAP: 0x91d8, selector 2 / 0x17 */
    return STATUS_SUCCESS;
}
static NTSTATUS WdPreProcess(PVOID buffer, ULONG length)
{
    (void)buffer; (void)length; /* GAP: 0x2454 */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI WdDeviceControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION irpSp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = irpSp->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLen = irpSp->Parameters.DeviceIoControl.InputBufferLength;
    PVOID buffer = Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS status;

    (void)DeviceObject;

    if (!ExAcquireRundownProtection(&g_ConfigRundown)) {
        status = 0xC0000056; /* observed constant */
        goto complete;
    }

    if ((code & 3) != 0) { /* observed: METHOD_BUFFERED required */
        status = STATUS_INVALID_PARAMETER;
        goto release;
    }
    if (inLen < 4) {
        status = STATUS_BUFFER_TOO_SMALL; /* 0xC0000023 */
        goto release;
    }
    if (buffer == NULL) {
        status = 0xC00000E8; /* observed constant */
        goto release;
    }
    status = WdPreProcess(buffer, inLen);
    if (!NT_SUCCESS(status))
        goto release;

    if (code == 0x8000A000) {
        if (inLen < 0x10) {
            status = STATUS_BUFFER_TOO_SMALL;
            goto release;
        }
        status = WdConfigureMain(buffer);
    } else if (code == 0x8000A004) {
        /* observed: xchg with global enable flag (returns previous value) */
        Irp->IoStatus.Information = InterlockedExchange(&g_InspectionEnabled, 1);
        status = STATUS_SUCCESS;
    } else if (code == 0x8000A008) {
        InterlockedExchange(&g_InspectionEnabled, 0);
        status = STATUS_SUCCESS;
    } else if ((code & ~4UL) == (0x8000A00C & ~4UL)) { /* observed mask-matched pair */
        USHORT selector = (code == 0x8000A00C) ? 2 : 0x17; /* observed */
        if (inLen < 8) {
            status = STATUS_BUFFER_TOO_SMALL;
            goto release;
        }
        status = WdConfigureSub(buffer, selector, inLen);
    } else {
        status = STATUS_INVALID_PARAMETER;
    }

release:
    ExReleaseRundownProtection(&g_ConfigRundown);
complete:
    Irp->IoStatus.Status = status;
    if (status != STATUS_SUCCESS || code != 0x8000A004)
        Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* unload (observed chain: 0x9b30 cleanup symmetric) */
static void NTAPI WdUnload(PDRIVER_OBJECT DriverObject)
{
    static const WCHAR symLink[] = L"\\??\\WdAiNisDrv";
    UNICODE_STRING uSymLink;

    if (g_StageWfp) {
        WdUnregisterCallouts();
        g_StageWfp = FALSE;
    }
    if (g_StageMonitor) {
        WdStopMonitor();
        g_StageMonitor = FALSE;
    }

    RtlInitUnicodeString(&uSymLink, symLink);
    IoDeleteSymbolicLink(&uSymLink);
    if (g_DeviceObject != NULL) {
        IoDeleteDevice(g_DeviceObject);
        g_DeviceObject = NULL;
    }
    (void)DriverObject;
}

/* ------------------------------------------------------------------ */
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    RTL_OSVERSIONINFOW osvi;
    NTSTATUS status;
    (void)RegistryPath;

    g_DriverObject = DriverObject;

    /* observed: version probe -> 0x52bc = 0x200 when Major>6 or (6,>=2) */
    RtlZeroMemory(&osvi, sizeof(osvi));
    osvi.dwOSVersionInfoSize = sizeof(osvi);
    RtlGetVersion(&osvi);
    if (osvi.dwMajorVersion > 6 ||
        (osvi.dwMajorVersion == 6 && osvi.dwMinorVersion >= 2)) {
        g_VersionConst = 0x200;
    }

    /* observed: *InitSafeBootMode > 0 -> refuse */
    if (*InitSafeBootMode > 0)
        return STATUS_FAILED_DRIVER_ENTRY;

    WdResolveDynamicRoutines();

    /* ExInitializeRundownProtection + IoWMIRegistrationControl observed
     * in init chain (0x9c9c/0x9d30 helpers, GAP detail). */
    static const ULONG tagRpIt = TAG_RP_IT; /* 'RpIt' used by GAP config path */
    (void)tagRpIt;
    ExInitializeRundownProtection(&g_ConfigRundown);
    IoWMIRegistrationControl((PDEVICE_OBJECT)DriverObject, WMIREG_ACTION_REGISTER);

    status = WdCreateSecureDevice();
    if (!NT_SUCCESS(status))
        return status;
    g_StageDevice = TRUE;

    status = WdStartMonitor();
    if (!NT_SUCCESS(status))
        goto fail;
    g_StageMonitor = TRUE;

    status = WdRegisterCallouts();
    if (!NT_SUCCESS(status))
        goto fail;
    g_StageWfp = TRUE;

    /* observed 0x9a30: registry class-key processing (GAP). */
    return STATUS_SUCCESS;

fail:
    WdUnload(DriverObject);
    return status;
}

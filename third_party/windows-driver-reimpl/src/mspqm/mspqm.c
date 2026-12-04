/*
 * mspqm.c - clean-room reimplementation of mspqm.sys behavioral contract
 *
 * MS Proxy Quality Manager (WDM KS proxy quality manager). Black-box only
 * (see analysis/mspqm_analysis.md). No Microsoft code reproduced.
 * Cannot load on DSE-enabled systems (unsigned).
 *
 * Observed contract:
 *   - DriverEntry: security-cookie init; DriverExtension->AddDevice = PAGE
 *     stub; MF[IRP_MJ_CREATE]=KsNullDriverUnload (verbatim observed);
 *     MF[IRP_MJ_POWER]=KsDefaultDispatchPower; MF[IRP_MJ_SYSTEM_CONTROL]=
 *     KsDefaultForwardIrp; MF slot +0x148=KsDefaultDispatchPnp (verbatim);
 *     KsSetMajorFunctionHandler(drv, 2) and (drv, 0xE).
 *   - PAGE callbacks: property handler, object-header alloc, cancelable
 *     queue management, fast-mutex critical sections (bodies GAP).
 *
 * GAP stubs: quality property set internals, PAGE callback bodies.
 */
#include <ntddk.h>
#include <wdm.h>

/* ---- ks.sys (manual declarations) ---- */
typedef PVOID KSDEVICE_HEADER;
typedef PVOID KSOBJECT_HEADER;
extern NTSTATUS __fastcall KsSetMajorFunctionHandler(PDRIVER_OBJECT, ULONG);
extern NTSTATUS __fastcall KsDefaultDispatchPnp(PDEVICE_OBJECT, PIRP);
extern NTSTATUS __fastcall KsDefaultDispatchPower(PDEVICE_OBJECT, PIRP);
extern NTSTATUS __fastcall KsDefaultForwardIrp(PDEVICE_OBJECT, PIRP);
extern NTSTATUS __fastcall KsNullDriverUnload(PDEVICE_OBJECT, PIRP);
extern NTSTATUS __fastcall KsAllocateDeviceHeader(KSDEVICE_HEADER *, ULONG, const void *);
extern NTSTATUS __fastcall KsAllocateObjectHeader(KSOBJECT_HEADER *, ULONG, const void *, PIRP, const void *);
extern NTSTATUS __fastcall KsSetDevicePnpAndBaseObject(PDEVICE_OBJECT, PDEVICE_OBJECT);
extern NTSTATUS __fastcall KsPropertyHandler(PFILE_OBJECT, PIRP, const void *, const void *);
extern NTSTATUS __fastcall KsDispatchSpecificProperty(PIRP, const void *);
extern void     __fastcall KsAddIrpToCancelableQueue(PLIST_ENTRY, ULONG, PIRP, ULONG, PVOID);
extern PIRP     __fastcall KsRemoveIrpFromCancelableQueue(PLIST_ENTRY, ULONG);
extern void     __fastcall KsCancelIo(PLIST_ENTRY, PFILE_OBJECT);

/* ---- observed constants ---- */
static const GUID g_ProxyQualityGuid = /* {97EBAACB-95BD-11D0-A3EA-00A0C9223196} */
    { 0x97EBAACB, 0x95BD, 0x11D0, { 0xA3, 0xEA, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } };
static const GUID g_ObjectGuid = /* {D16AD380-AC1A-11CF-A5D6-28DB04C10000} (.guids) */
    { 0xD16AD380, 0xAC1A, 0x11CF, { 0xA5, 0xD6, 0x28, 0xDB, 0x04, 0xC1, 0x00, 0x00 } };

static ULONGLONG g_Cookie;
static ULONGLONG g_CookieComplement;

/* ------------------------------------------------------------------ */
/* AddDevice (observed PAGE 0x7010 stub; body GAP) */
static NTSTATUS NTAPI MspqmAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT deviceObject = NULL;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &deviceObject);
    if (!NT_SUCCESS(status))
        return status;
    status = IoAttachDeviceToDeviceStack(deviceObject, PhysicalDeviceObject) != NULL
             ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
    if (NT_SUCCESS(status))
        (void)KsSetDevicePnpAndBaseObject(deviceObject, PhysicalDeviceObject);
    else
        IoDeleteDevice(deviceObject);
    return status;
}

/* ------------------------------------------------------------------ */
/* quality property handler (observed PAGE 0x7110; body GAP) */
static NTSTATUS NTAPI MspqmPropertyHandler(PIRP Irp, const void *data)
{
    (void)Irp; (void)data;
    return STATUS_NOT_IMPLEMENTED;
}

/* cancelable queue worker (observed 0x7620 domain; body GAP) */
static NTSTATUS NTAPI MspqmQueueWorker(PLIST_ENTRY queue, PIRP Irp)
{
    (void)queue;
    if (Irp == NULL)
        return STATUS_INVALID_PARAMETER;
    /* GAP: KsAddIrpToCancelableQueue/KsRemoveIrpFromCancelableQueue pacing */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    (void)RegistryPath;

    g_Cookie = 0x2B992DDFA232ULL;           /* observed default */
    g_CookieComplement = ~g_Cookie;

    /* observed wiring */
    DriverObject->DriverExtension->AddDevice = MspqmAddDevice;
    DriverObject->MajorFunction[0] = KsNullDriverUnload;          /* verbatim observed */
    DriverObject->MajorFunction[IRP_MJ_POWER] = KsDefaultDispatchPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = KsDefaultForwardIrp;
    *(PVOID *)&DriverObject->MajorFunction[IRP_MJ_PNP] = (PVOID)KsDefaultDispatchPnp;

    KsSetMajorFunctionHandler(DriverObject, 2);
    KsSetMajorFunctionHandler(DriverObject, 0xE);

    (void)g_ProxyQualityGuid;
    (void)g_ObjectGuid;
    (void)MspqmPropertyHandler;
    (void)MspqmQueueWorker;
    (void)KsAllocateDeviceHeader;
    (void)KsAllocateObjectHeader;
    (void)KsPropertyHandler;
    (void)KsDispatchSpecificProperty;
    (void)KsAddIrpToCancelableQueue;
    (void)KsRemoveIrpFromCancelableQueue;
    (void)KsCancelIo;

    return STATUS_SUCCESS;
}

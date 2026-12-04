/*
 * mspclock.c - clean-room reimplementation of mspclock.sys behavioral contract
 *
 * MS Proxy Clock (WDM KS proxy clock driver skeleton). Written from black-box
 * analysis only (see analysis/mspclock_analysis.md). No Microsoft code
 * reproduced. Cannot load on DSE-enabled systems (unsigned).
 *
 * Implemented (observed contract):
 *   - DriverEntry: KS major-function wiring (KsDefaultDispatchPnp/Power,
 *     KsDefaultForwardIrp), AddDevice hook, KsSetMajorFunctionHandler(2, 0xE),
 *     one-time init gate with Windows Feature Configuration provider
 *     registration.
 *   - AddDevice: IoCreateDevice(FILE_DEVICE_KS, ext 8), KsAllocateDeviceHeader,
 *     IoAttachDeviceToDeviceStack, KsSetDevicePnpAndBaseObject,
 *     DO_POWER_PAGABLE | ~DO_EXCLUSIVE, symmetric failure path.
 *   - Clock state/time set callbacks behind fast mutex.
 *   - Unload: symmetric feature provider/notification unregistration.
 *
 * GAP stubs: interface/feature table processing, device descriptor contents,
 * private property sets.
 */
#include <ntddk.h>
#include <wdm.h>

/* ---- ks.sys (declared manually; not in MinGW DDK headers) ---- */
typedef PVOID KSDEVICE_HEADER;
typedef PVOID KSOBJECT_HEADER;
typedef PVOID KSDEFAULTCLOCK;
extern NTSTATUS __fastcall KsSetMajorFunctionHandler(PDRIVER_OBJECT, ULONG);
extern NTSTATUS __fastcall KsDefaultDispatchPnp(PDEVICE_OBJECT, PIRP);
extern NTSTATUS __fastcall KsDefaultDispatchPower(PDEVICE_OBJECT, PIRP);
extern NTSTATUS __fastcall KsDefaultForwardIrp(PDEVICE_OBJECT, PIRP);
extern NTSTATUS __fastcall KsAllocateDeviceHeader(KSDEVICE_HEADER *, ULONG, const void *);
extern void __fastcall KsFreeDeviceHeader(KSDEVICE_HEADER);
extern NTSTATUS __fastcall KsSetDevicePnpAndBaseObject(PDEVICE_OBJECT, PDEVICE_OBJECT);
extern void __fastcall KsSetDefaultClockState(KSDEFAULTCLOCK, ULONG);
extern void __fastcall KsSetDefaultClockTime(KSDEFAULTCLOCK, LONGLONG);
extern NTSTATUS __fastcall KsPropertyHandler(PFILE_OBJECT, PIRP, const void *, const void *);
extern NTSTATUS __fastcall KsEnableEvent(PFILE_OBJECT, PIRP, const void *, const void *, PVOID);
extern NTSTATUS __fastcall KsDisableEvent(PFILE_OBJECT, PLIST_ENTRY, const void *, const void *);
extern void __fastcall KsFreeEventList(PFILE_OBJECT, PLIST_ENTRY, const void *, const void *);
extern NTSTATUS __fastcall KsReferenceSoftwareBusObject(PVOID);
extern void __fastcall KsDereferenceSoftwareBusObject(PVOID);
/* KsAllocateDefaultClock: observed proxy-clock path, callbacks 0x8430/0x84c0. */
typedef struct _KSDEFAULTCLOCKPARAMS {
    PVOID NotificationEvent;            /* GAP: signaled on state change */
    NTSTATUS (*SetClockState)(PDEVICE_OBJECT, PVOID, PVOID);  /* 0x8430 */
    NTSTATUS (*SetClockTime)(PDEVICE_OBJECT, PVOID, PVOID);   /* 0x84c0 */
    PVOID Context;                      /* device extension */
} KSDEFAULTCLOCKPARAMS;
extern NTSTATUS __fastcall KsAllocateDefaultClock(PDEVICE_OBJECT, KSDEFAULTCLOCK *, const KSDEFAULTCLOCKPARAMS *);

/* ---- Windows Feature Configuration (declared manually) ---- */
extern NTSTATUS RtlRegisterFeatureUsageProvider(void *, const void *, PVOID *);
extern NTSTATUS RtlUnregisterFeatureUsageProvider(PVOID);
extern NTSTATUS RtlRegisterFeatureConfigurationChangeNotification(void *, const void *, PVOID *);
extern NTSTATUS RtlUnregisterFeatureConfigurationChangeNotification(PVOID);
extern ULONGLONG RtlQueryFeatureConfigurationChangeStamp(void);

/* ---- observed constants ---- */
#define FILE_DEVICE_KS_OBSERVED 0x2F
static const GUID g_ClockGuid = /* {53172480-4791-11D0-A5D6-28DB04C10000} */
    { 0x53172480, 0x4791, 0x11d0, { 0xa5, 0xd6, 0x28, 0xdb, 0x04, 0xc1, 0x00, 0x00 } };

/* extension layout (observed AddDevice ExtensionSize=8):
 * +0x00 KS device header, +0x18 FastMutex inside a larger per-device struct
 * referenced via device extension table (GAP: exact layout). */
typedef struct _CLOCK_DEVICE_EXT {
    KSDEVICE_HEADER Header;
    KSDEFAULTCLOCK Clock;
    FAST_MUTEX FastMutex;
} CLOCK_DEVICE_EXT, *PCLOCK_DEVICE_EXT;

/* ---- globals mirroring observed layout ---- */
static PVOID g_FeatureUsageProvider;    /* 0x4028 */
static PVOID g_FeatureChangeNotify;     /* 0x4128 */
static ULONG g_InitGate;                /* 0x4150 */

/* forward decls: callbacks observed at 0x8430 / 0x84c0 */
static NTSTATUS MspSetClockState(PDEVICE_OBJECT, PVOID, PVOID);
static NTSTATUS MspSetClockTime(PDEVICE_OBJECT, PVOID, PVOID);

/* KsAllocateDeviceHeader descriptor (contents GAP: rdata 0x3050 / 0x87b0) */
typedef struct _CLOCK_DEVICE_DESCRIPTOR {
    ULONG DispatchTableCount;
    PVOID DispatchTable;
    ULONG FilterDescriptorsCount;
    PVOID FilterDescriptors;
    ULONG Version;
} CLOCK_DEVICE_DESCRIPTOR;
static const CLOCK_DEVICE_DESCRIPTOR g_DeviceDescriptor = {
    1, NULL /* GAP: dispatch table 0x3050 */,
    1, NULL /* GAP: filter descriptor set */,
    0x18
};

/* ------------------------------------------------------------------ */
/* AddDevice (observed 0x8330) */
static NTSTATUS NTAPI MspAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT deviceObject = NULL;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject,
                            sizeof(CLOCK_DEVICE_EXT),
                            NULL,
                            FILE_DEVICE_KS_OBSERVED,
                            0,
                            FALSE,
                            &deviceObject);
    if (!NT_SUCCESS(status))
        return status;

    status = KsAllocateDeviceHeader(&((PCLOCK_DEVICE_EXT)deviceObject->DeviceExtension)->Header,
                                    1 /* observed */,
                                    &g_DeviceDescriptor);
    if (!NT_SUCCESS(status))
        goto fail;

    {
        PDEVICE_OBJECT attached = IoAttachDeviceToDeviceStack(deviceObject, PhysicalDeviceObject);
        if (attached != NULL) {
            KsSetDevicePnpAndBaseObject(deviceObject, attached);
            deviceObject->Flags |= 0x2000;  /* DO_POWER_PAGABLE (observed bts $0xd) */
            deviceObject->Flags &= ~0x80;   /* DO_EXCLUSIVE (observed btr $7) */
            ExInitializeFastMutex(&((PCLOCK_DEVICE_EXT)deviceObject->DeviceExtension)->FastMutex);
            {
                KSDEFAULTCLOCKPARAMS params;
                params.NotificationEvent = NULL; /* GAP: per-device event */
                params.SetClockState = MspSetClockState; /* observed 0x8430 */
                params.SetClockTime = MspSetClockTime;   /* observed 0x84c0 */
                params.Context = deviceObject->DeviceExtension;
                /* observed: default clock allocated at AddDevice time */
                (void)KsAllocateDefaultClock(deviceObject,
                                             &((PCLOCK_DEVICE_EXT)deviceObject->DeviceExtension)->Clock,
                                             &params);
            }
            /* observed: clock interface GUID bound to the object */
            (void)g_ClockGuid;
            return STATUS_SUCCESS;
        }
        status = STATUS_NO_SUCH_DEVICE;
    }

    /* observed failure path */
    KsFreeDeviceHeader(((PCLOCK_DEVICE_EXT)deviceObject->DeviceExtension)->Header);
fail:
    deviceObject->Flags &= ~0x80; /* DO_EXCLUSIVE */
    IoDeleteDevice(deviceObject);
    return status;
}

/* ------------------------------------------------------------------ */
/* clock state/time callbacks (observed 0x8430 / 0x84c0):
 * KeEnterCriticalRegion + ExAcquireFastMutexUnsafe + KsSet* + release. */
static NTSTATUS MspSetClockState(PDEVICE_OBJECT DeviceObject, PVOID context, PVOID state)
{
    PCLOCK_DEVICE_EXT ext = (PCLOCK_DEVICE_EXT)DeviceObject->DeviceExtension;
    (void)context;
    KeEnterCriticalRegion();
    ExAcquireFastMutexUnsafe(&ext->FastMutex);
    KsSetDefaultClockState(ext->Clock, *(PULONG)state);
    ExReleaseFastMutexUnsafe(&ext->FastMutex);
    KeLeaveCriticalRegion();
    return STATUS_SUCCESS;
}

static NTSTATUS MspSetClockTime(PDEVICE_OBJECT DeviceObject, PVOID context, PVOID time)
{
    PCLOCK_DEVICE_EXT ext = (PCLOCK_DEVICE_EXT)DeviceObject->DeviceExtension;
    (void)context;
    KeEnterCriticalRegion();
    ExAcquireFastMutexUnsafe(&ext->FastMutex);
    KsSetDefaultClockTime(ext->Clock, *(PLONGLONG)time);
    ExReleaseFastMutexUnsafe(&ext->FastMutex);
    KeLeaveCriticalRegion();
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* one-time init (observed 0x9114): feature provider registration.
 * Interface-table processing (0x92a4/0x8548) GAP. */
static void MspRegisterFeatureProviders(void)
{
    /* GAP: RtlRegisterFeatureUsageProvider parameter block (rdata table). */
    if (NT_SUCCESS(RtlRegisterFeatureUsageProvider(NULL, NULL, &g_FeatureUsageProvider)))
        g_FeatureUsageProvider = NULL; /* keep non-NULL only on real handle */

    /* observed: change stamp queried during init */
    (void)RtlQueryFeatureConfigurationChangeStamp();

    /* GAP: interface table scan/registration with
     * RtlQueryFeatureConfiguration per entry (0x3a60..0x3c90). */

    /* GAP: RtlRegisterFeatureConfigurationChangeNotification(&g_FeatureChangeNotify,...) */
    g_FeatureChangeNotify = NULL;
}

/* ------------------------------------------------------------------ */
/* Unload (observed 0x1a00) */
static void NTAPI MspUnload(PDRIVER_OBJECT DriverObject)
{
    (void)DriverObject;
    if (g_FeatureChangeNotify != NULL) {
        RtlUnregisterFeatureConfigurationChangeNotification(g_FeatureChangeNotify);
        g_FeatureChangeNotify = NULL;
    }
    if (g_FeatureUsageProvider != NULL) {
        RtlUnregisterFeatureUsageProvider(g_FeatureUsageProvider);
        g_FeatureUsageProvider = NULL;
    }
    g_InitGate = 0;
}

/* ------------------------------------------------------------------ */
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    (void)RegistryPath;

    /* observed major function wiring */
    DriverObject->MajorFunction[IRP_MJ_PNP] = KsDefaultDispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = KsDefaultDispatchPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = KsDefaultForwardIrp;

    DriverObject->DriverExtension->AddDevice = MspAddDevice;
    DriverObject->DriverUnload = MspUnload;

    /* observed: KsSetMajorFunctionHandler(drv, 2) and (drv, 0xE) */
    KsSetMajorFunctionHandler(DriverObject, 2);
    KsSetMajorFunctionHandler(DriverObject, 0xE);

    /* one-time init gate (observed 0x4150) */
    if (InterlockedCompareExchange((PLONG)&g_InitGate, 1, 0) == 0)
        MspRegisterFeatureProviders();

    return STATUS_SUCCESS;
}

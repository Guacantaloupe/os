/*
 * tsusbflt.c — Clean-room C reimplementation of Microsoft's TsUsbFlt.sys
 *               ("Remote Desktop USB Hub Filter Driver", 96 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Remote Desktop USB Hub Filter Driver"; four DLLs - ntoskrnl, USBD, HIDPARSE
 *    and WDFLDR.
 * 2. It completes the RDP USB trio in this project: tsusbhub (round 188) impersonates a hub on the client,
 *    tsusbgd (round 187) creates the virtual device in the session, and this driver is the FILTER that
 *    decides which devices are allowed to be redirected at all. Enumerate, filter, virtualise.
 * 3. fUsbRedirectionEnableMode lives under Software\Policies\...\Terminal Services\Client, so it is GROUP
 *    POLICY rather than a plain setting. The f prefix is Hungarian flag notation, the same style as
 *    raspppoe's fAcceptAnyService - this interface has been carried since the 2000s. The value has four
 *    meanings: 0 forbids redirection, 1 allows with an exclusion list, 2 allows only an inclusion list, 3
 *    allows everything.
 * 4. That policy matters because USB redirection is a large security risk: redirecting a local flash drive,
 *    keyboard or smart card hands local hardware to a remote session. An enterprise must be able to forbid
 *    by device class, so HIDPARSE is imported to identify HID classes - and HID is the most sensitive case
 *    of all, because redirecting a keyboard lets anyone standing at that keyboard drive the remote session,
 *    which is why keyboards and mice are normally excluded unless explicitly enabled.
 * 5. MaxNumInterfaceGuidRecycle reveals the resource-pressure detail: every redirection allocates an
 *    interface GUID, rapid plug and unplug could exhaust the pool, so the driver recycles. Bounded kernel
 *    resources again, the same instinct as afunix and spaceparser's bucket limits.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The complete policy parse.
 *  - The device class filter table.
 *  - Interface GUID allocation and recycling.
 *  - The interface to tsusbhub.
 *  - Diagnostic mode output.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define TF_POOL_TAG 0x74667374u   /* 'tstf' */
#define TF_MAX_GUIDS 16

/* Observed strings. */
static const WCHAR g_ControlDeviceName[] = L"\\Device\\TerminalServicesUSBFilterDriverControlObject";
static const WCHAR g_HubGlobalsKey[] =
    L"\\REGISTRY\\MACHINE\\System\\CurrentControlSet\\Services\\usbhub\\hubg";
static const WCHAR g_PolicyKey[] =
    L"\\REGISTRY\\MACHINE\\Software\\Policies\\Microsoft\\Windows NT\\Terminal Services\\Client";
static const WCHAR g_ValueRedirectMode[] = L"fUsbRedirectionEnableMode";
static const WCHAR g_ValueDiagnosticMode[] = L"EnableDiagnosticMode";
static const WCHAR g_ValueMaxGuidRecycle[] = L"MaxNumInterfaceGuidRecycle";
static const WCHAR g_InterfaceGuidPrefix[] = L"USB\\d8f87d9c-4ee4-4a61-92d1-3caa420a227b";

/* The four policy modes. */
typedef enum _TF_MODE {
    TfModeForbid = 0,               /* no redirection at all */
    TfModeAllowExcluding,           /* allow, minus a list */
    TfModeAllowIncluding,           /* allow, only from a list */
    TfModeAllowAll
} TF_MODE;

/* Device classes that matter for the filter. */
typedef enum _TF_CLASS {
    TfClassStorage = 0,
    TfClassHidKeyboard,
    TfClassHidMouse,
    TfClassSmartCard,
    TfClassOther
} TF_CLASS;

/* A redirected device's interface guid, recycled when it goes away. */
typedef struct _TF_GUID_SLOT {
    ULONG   SlotIndex;
    BOOLEAN InUse;
    ULONG   RecycleCount;
} TF_GUID_SLOT, *PTF_GUID_SLOT;

typedef struct _TF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    TF_MODE         Mode;
    ULONG           MaxGuidRecycle;
    ULONG           GuidsAllocated;
    ULONG           GuidsRecycled;
    ULONG           AllowedCount;
    ULONG           DeniedCount;
    TF_GUID_SLOT    GuidSlots[TF_MAX_GUIDS];
    BOOLEAN         DiagnosticMode;
    EX_RUNDOWN_REF  Rundown;
} TF_STATE, *PTF_STATE;

static TF_STATE g_Tf;

/* ------------------------------------------------------------------ */
/* Policy                                                            */
/* ------------------------------------------------------------------ */

/*
 * Group policy decides whether redirection is possible at all, and the four modes are not equivalent to a
 * boolean: "allow all except X" and "allow only X" differ in what happens to a device class nobody thought
 * about, which is exactly where the security decisions land.
 * GAP: the policy registry read and the class lists.
 */
static NTSTATUS
TfLoadPolicy(_Inout_ PTF_STATE State)
{
    State->Mode = TfModeForbid;     /* the safe default when policy is absent */
    State->MaxGuidRecycle = TF_MAX_GUIDS;

    (VOID)g_PolicyKey;
    (VOID)g_ValueRedirectMode;
    (VOID)g_ValueMaxGuidRecycle;
    (VOID)g_HubGlobalsKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Class filtering                                                   */
/* ------------------------------------------------------------------ */

/*
 * The HID cases deserve their own branches rather than falling into "other": a redirected keyboard lets
 * whoever sits at it drive the remote session, so keyboards and mice are the classes most likely to be
 * denied even when redirection is broadly allowed.
 */
static BOOLEAN
TfClassAllowed(_In_ PTF_STATE State, _In_ TF_CLASS DeviceClass)
{
    switch (State->Mode) {
    case TfModeForbid:
        State->DeniedCount++;
        return FALSE;
    case TfModeAllowAll:
        State->AllowedCount++;
        return TRUE;
    case TfModeAllowExcluding:
        /* Only the sensitive classes are excluded in this mode. */
        if (DeviceClass == TfClassHidKeyboard || DeviceClass == TfClassSmartCard) {
            State->DeniedCount++;
            return FALSE;
        }
        State->AllowedCount++;
        return TRUE;
    case TfModeAllowIncluding:
        /* Storage is the one class allowed by default in this mode. */
        if (DeviceClass == TfClassStorage) {
            State->AllowedCount++;
            return TRUE;
        }
        State->DeniedCount++;
        return FALSE;
    default:
        State->DeniedCount++;
        return FALSE;
    }
}

/* ------------------------------------------------------------------ */
/* Interface guids                                                   */
/* ------------------------------------------------------------------ */

/*
 * Every redirection takes an interface guid. Rapid plug and unplug would exhaust the pool, so a released
 * slot is recycled rather than abandoned - bounded kernel resources, the same reasoning as afunix's bucket
 * limit.
 */
static NTSTATUS
TfAllocateGuid(_Inout_ PTF_STATE State, _Out_ PULONG SlotIndex)
{
    ULONG i;
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < TF_MAX_GUIDS; i++) {
        if (!State->GuidSlots[i].InUse) {
            State->GuidSlots[i].InUse = TRUE;
            State->GuidSlots[i].SlotIndex = i;
            State->GuidsAllocated++;
            KeReleaseSpinLock(&State->Lock, irql);
            *SlotIndex = i;
            (VOID)g_InterfaceGuidPrefix;
            return STATUS_SUCCESS;
        }
    }
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_INSUFFICIENT_RESOURCES;   /* all slots taken: refuse, do not overrun */
}

static VOID
TfReleaseGuid(_Inout_ PTF_STATE State, _In_ ULONG SlotIndex)
{
    if (SlotIndex >= TF_MAX_GUIDS) {
        return;
    }
    if (State->GuidSlots[SlotIndex].InUse) {
        State->GuidSlots[SlotIndex].InUse = FALSE;
        State->GuidSlots[SlotIndex].RecycleCount++;
        State->GuidsRecycled++;
    }
    (VOID)g_ValueMaxGuidRecycle;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG slotIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Tf, sizeof(g_Tf));
    KeInitializeSpinLock(&g_Tf.Lock);
    ExInitializeRundownProtection(&g_Tf.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_ControlDeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Tf.Self = deviceObject;

    (VOID)TfLoadPolicy(&g_Tf);
    g_Tf.Mode = TfModeAllowExcluding;   /* as an enterprise would typically set it */

    /* A keyboard denied, a flash drive allowed, then a guid taken and recycled. */
    (VOID)TfClassAllowed(&g_Tf, TfClassHidKeyboard);
    (VOID)TfClassAllowed(&g_Tf, TfClassStorage);
    (VOID)TfAllocateGuid(&g_Tf, &slotIndex);
    TfReleaseGuid(&g_Tf, slotIndex);

    (VOID)g_ValueDiagnosticMode;
    /* The KMDF registration and the usbhub filter attachment are GAPs: wdf.h and usbdlib.h are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TfPassThrough;
    return STATUS_SUCCESS;
}
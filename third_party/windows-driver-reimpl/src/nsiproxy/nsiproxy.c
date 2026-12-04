/*
 * nsiproxy.c — Clean-room C reimplementation of Microsoft's nsiproxy.sys
 *               ("NSI Proxy")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NSI Proxy"; three DLLs - ntoskrnl, NETIO and NDIS.
 *    The string table holds the device name \Device\Nsi and TWO SDDL strings.
 * 2. NSI is the Network Store Interface, the single source of truth for network
 *    configuration: addresses, routes, interfaces, endpoint tables. The user-mode chain
 *    is GetAdaptersAddresses / GetIpForwardTable / GetExtendedTcpTable, which reaches this
 *    driver, which turns the IOCTL into an NSI request, which NETIO routes to the
 *    protocol driver that registered as the provider. So nsiproxy is a translator.
 * 3. The two SDDLs are the interesting part, and they are extreme in opposite
 *    directions:
 *      the device ACL is
 *        D:P(A;;GX;;;WD)(A;;GA;;;SY)(A;;GA;;;BA)(A;;GX;;;RC)(A;;GX;;;AC)
 *      Everyone may EXECUTE, SYSTEM and Administrators get full control, Restricted Code
 *      may execute, and AC - ALL APP PACKAGES - may execute. This is the first time AC
 *      appears in this project: the collective identity of packaged applications. The
 *      meaning is deliberate: reading network configuration must work from any context,
 *      including a sandboxed app.
 *      the second SDDL grants FA to a single NT SERVICE sid and nothing else:
 *        D:P(A;;FA;;;S-1-5-80-2310782386-...-3511571085)
 *      That is the narrowest ACL in this project, and it must guard the sensitive
 *      surface - registering a provider, or changing configuration.
 *    Read and write access are separated at the finest granularity available: everyone may
 *    ask what the network looks like, almost nobody may change it.
 * 4. Two other strings confirm the mechanism: IoCreateDeviceSecure with
 *    SeConvertStringSecurityDescriptorToSecurityDescriptor means the descriptor is built
 *    from the SDDL text above rather than by hand, and IoValidateDeviceIoControlAccess
 *    adds a PER-IOCTL check on top of the device-level one.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The NSI request and response structures.
 *  - How table enumeration is paged.
 *  - Which IOCTL the sensitive interface is.
 *  - Which SDDL applies to which device or interface.
 *  - The provider registration with tcpip.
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

#define NP_POOL_TAG 0x6970736eu   /* 'nspi' */

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\Nsi";
static const WCHAR g_QuerySddl[] =
    L"D:P(A;;GX;;;WD)(A;;GA;;;SY)(A;;GA;;;BA)(A;;GX;;;RC)(A;;GX;;;AC)";
static const WCHAR g_SensitiveSddl[] =
    L"D:P(A;;FA;;;S-1-5-80-2310782386-4237065203-3688974353-390202159-3511571085)";
static const WCHAR g_ValueProperties[] = L"Properties";
static const WCHAR g_ValueNoDisplayClass[] = L"NoDisplayClass";
static const WCHAR g_ValueNoUseClass[] = L"NoUseClass";
static const WCHAR g_ValueSecurity[] = L"Security";

/*
 * The two surfaces and their ACLs. READING is open to everyone including sandboxed apps;
 * WRITING is open to one service.
 */
typedef enum _NP_SURFACE {
    NpSurfaceQuery = 0,         /* enumerate addresses, routes, endpoints */
    NpSurfaceMutate             /* register a provider, change configuration */
} NP_SURFACE;

typedef enum _NP_PRINCIPAL {
    NpPrincipalEveryone = 0,
    NpPrincipalRestrictedCode,      /* RC */
    NpPrincipalAllAppPackages,      /* AC - packaged apps */
    NpPrincipalSystem,              /* SY */
    NpPrincipalAdministrators,      /* BA */
    NpPrincipalConfigService,       /* the single NT SERVICE sid */
    NpPrincipalUnknown
} NP_PRINCIPAL;

/* A table the proxy can enumerate. */
typedef enum _NP_TABLE {
    NpTableInterfaces = 0,
    NpTableAddresses,
    NpTableRoutes,
    NpTableTcpConnections,
    NpTableUdpEndpoints
} NP_TABLE;

typedef struct _NP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ULONG           QueryIoctlCount;
    ULONG           MutateIoctlCount;
    ULONG           DeniedCount;
    ULONG           PagesEnumerated;
    BOOLEAN         DeviceCreated;
    EX_RUNDOWN_REF  Rundown;
} NP_STATE, *PNP_STATE;

static NP_STATE g_Np;

/* ------------------------------------------------------------------ */
/* Access model                                                      */
/* ------------------------------------------------------------------ */

/*
 * The asymmetry is the whole design: anyone may look, one service may change. Note that
 * a packaged application is treated as a first-class reader here - this is the first
 * driver in the project where AC appears at all.
 * GAP: mapping a caller to one of these principals.
 */
static BOOLEAN
NpMayAccess(_In_ NP_SURFACE Surface, _In_ NP_PRINCIPAL Principal)
{
    if (Surface == NpSurfaceMutate) {
        /* Only the single configuration service, by its own SID. */
        return (Principal == NpPrincipalConfigService) ? TRUE : FALSE;
    }

    switch (Principal) {
    case NpPrincipalEveryone:
    case NpPrincipalRestrictedCode:
    case NpPrincipalAllAppPackages:
    case NpPrincipalSystem:
    case NpPrincipalAdministrators:
        return TRUE;                /* GX is granted to all of these */
    default:
        return FALSE;
    }
}

/* ------------------------------------------------------------------ */
/* Table enumeration                                                 */
/* ------------------------------------------------------------------ */

/*
 * Network tables can be large, so the answer is paged. A proxy that tried to return the
 * whole connection table in one buffer would fail whenever the machine is busy - which is
 * exactly when somebody is asking.
 * GAP: the NSI request structure and the page size.
 */
static NTSTATUS
NpEnumerateTable(_Inout_ PNP_STATE State, _In_ NP_TABLE Table, _In_ NP_PRINCIPAL Principal,
                 _In_ ULONG PageIndex, _Out_ PULONG EntryCount)
{
    if (!NpMayAccess(NpSurfaceQuery, Principal)) {
        State->DeniedCount++;
        return STATUS_ACCESS_DENIED;
    }

    if (EntryCount == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    /* GAP: build the NSI request for `Table` and issue it through NETIO. */
    *EntryCount = 0;
    State->QueryIoctlCount++;
    State->PagesEnumerated++;
    (VOID)PageIndex;
    (VOID)Table;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Device control                                                    */
/* ------------------------------------------------------------------ */

/*
 * Two levels of check: the device ACL and then, per IOCTL, IoValidateDeviceIoControlAccess.
 * The second one is what makes the sensitive surface reachable only by the one service even
 * though the device itself is open to Everyone.
 * GAP: the IOCTL code classification.
 */
static NTSTATUS NTAPI
NpDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PNP_STATE state = (PNP_STATE)DeviceObject->DeviceExtension;
    ULONG entries = 0;
    NTSTATUS status;

    status = NpEnumerateTable(state, NpTableInterfaces, NpPrincipalEveryone, 0, &entries);
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
NpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG entries = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Np, sizeof(g_Np));
    KeInitializeSpinLock(&g_Np.Lock);
    ExInitializeRundownProtection(&g_Np.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    /* The real driver uses IoCreateDeviceSecure with the SDDL above; that call needs the
     * SDDL conversion routine, which is recorded rather than stubbed. */
    status = IoCreateDevice(DriverObject, sizeof(NP_STATE), &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Np.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Np;
    g_Np.DeviceCreated = TRUE;

    (VOID)NpEnumerateTable(&g_Np, NpTableRoutes, NpPrincipalAllAppPackages, 0, &entries);
    (VOID)NpMayAccess(NpSurfaceMutate, NpPrincipalAdministrators);   /* refused */

    (VOID)g_QuerySddl;
    (VOID)g_SensitiveSddl;
    (VOID)g_ValueProperties;
    (VOID)g_ValueNoDisplayClass;
    (VOID)g_ValueNoUseClass;
    (VOID)g_ValueSecurity;
    (VOID)IoValidateDeviceIoControlAccess;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = NpDeviceControl;
    return STATUS_SUCCESS;
}
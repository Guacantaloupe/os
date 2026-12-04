/*
 * tcpipreg.c — Clean-room C reimplementation of Microsoft's tcpipreg.sys
 *               ("TCP/IP Registry Compatibility Driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "TCP/IP Registry Compatibility Driver"; two DLLs only
 *    - ntoskrnl (47) and NETIO (15) - and that split IS the design.
 * 2. The two halves:
 *      ntoskrnl side is the registry: ZwOpenKey / ZwQueryKey / ZwEnumerateKey /
 *          ZwEnumerateValueKey / ZwQueryValueKey / ZwSetValueKey /
 *          ZwDeleteValueKey / ZwNotifyChangeKey, plus
 *          RtlIpv4StringToAddressW and RtlIpv4AddressToStringW for the text form
 *          of an address.
 *      NETIO side is NSI, the modern parameter interface: NsiSetParameter,
 *          NsiSetAllParameters, NsiEnumerateObjectsAllParametersEx,
 *          NsiClearPersistentSetting, the legacy handler pair, and the NMR
 *          client calls (NmrRegisterClient, NmrClientAttachProvider).
 *          RtlInvokeStartRoutines / RtlInvokeStopRoutines are what puts the
 *          parameters in at stack start.
 *    So the driver is a BRIDGE: the registry is the old, persisted interface, NSI
 *    is the live one, and this is the shim between them. That is the "Registry
 *    Compatibility" in the name.
 * 3. Strings name the parameters it carries: Tcpip\Parameters and its Interfaces
 *    subkey, MaxUserPort, Tcp1323Opts, DefaultTTL, DisableIPSourceRouting,
 *    ArpRetryCount, IPAutoconfigurationSubnet, IPAutoconfigurationMask - the
 *    classic tuning set.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The name-to-NSI-parameter mapping table.
 *  - The ordering between the start routine and NSI registration.
 *  - The re-read policy on notification.
 *  - Which parameters are read-only.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* NETIO NSI surface (netiodef.h is absent here). */
NTKERNELAPI NTSTATUS NTAPI NsiSetParameter(_In_ ULONG Reserved, _In_ PVOID Parameter,
                                           _In_ ULONG Action);
NTKERNELAPI NTSTATUS NTAPI NsiSetAllParameters(_In_ ULONG Reserved, _In_ ULONG Action,
                                               _In_ PVOID Parameters, _In_ ULONG Count);
NTKERNELAPI NTSTATUS NTAPI NsiEnumerateObjectsAllParametersEx(_In_ ULONG Reserved,
                                                              _In_ PVOID Request);
NTKERNELAPI NTSTATUS NTAPI NsiClearPersistentSetting(_In_ ULONG Reserved, _In_ PVOID Setting);
NTKERNELAPI NTSTATUS NTAPI NmrRegisterClient(_In_ PVOID ClientCharacteristics,
                                             _In_ PVOID ClientContext,
                                             _Out_ PVOID *NmrClientHandle);
NTKERNELAPI VOID NTAPI NmrDeregisterClient(_In_ PVOID NmrClientHandle);
NTKERNELAPI NTSTATUS NTAPI NmrClientAttachProvider(_In_ PVOID NmrClientHandle,
                                                   _In_opt_ PVOID ClientBindingContext,
                                                   _In_opt_ PVOID ProviderContext,
                                                   _Out_opt_ PVOID *ProviderBindingContext);
NTKERNELAPI NTSTATUS NTAPI RtlIpv4AddressToStringW(_In_ PVOID Address, _Out_ PWSTR String);

/* The IP helpers the driver actually uses. */
NTKERNELAPI NTSTATUS NTAPI RtlIpv4StringToAddressW(_In_ PCWSTR String,
                                                   _In_ BOOLEAN Strict,
                                                   _Out_ PWSTR *Terminator,
                                                   _Out_ PVOID Address);

#define TR_POOL_TAG 0x72677074u   /* 'tpgr' */
#define TR_MAX_PARAMETERS 32

/* Observed strings. */
static const WCHAR g_ParametersKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters";
static const WCHAR g_InterfacesKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces";

/* The parameter names the driver carries, verbatim. */
static const WCHAR * const g_ParameterNames[] = {
    L"MaxUserPort",
    L"Tcp1323Opts",
    L"DefaultTTL",
    L"DisableIPSourceRouting",
    L"ArpRetryCount",
    L"IPAutoconfigurationSubnet",
    L"IPAutoconfigurationMask"
};

typedef enum _TR_PARAM_TYPE {
    TrParamDword = 0,           /* most of the list */
    TrParamIpAddress,           /* needs text/binary conversion */
    TrParamMask                 /* needs prefix-length conversion */
} TR_PARAM_TYPE;

typedef struct _TR_PARAMETER {
    PCWSTR          Name;
    TR_PARAM_TYPE   Type;
    ULONG           Value;
    BOOLEAN         Dirty;      /* changed in the registry, not yet pushed to NSI */
} TR_PARAMETER, *PTR_PARAMETER;

typedef struct _TR_STATE {
    PDEVICE_OBJECT      Self;
    PVOID               NmrClientHandle;
    KSPIN_LOCK          Lock;
    TR_PARAMETER        Parameters[TR_MAX_PARAMETERS];
    ULONG               ParameterCount;
    HANDLE              ChangeNotification;
    BOOLEAN             StackStarted;
} TR_STATE, *PTR_STATE;

static TR_STATE g_Tr;

/* ------------------------------------------------------------------ */
/* IP address / mask conversion                                      */
/* ------------------------------------------------------------------ */

/*
 * IPAutoconfigurationSubnet is stored as text, and the mask must be converted
 * between prefix length and dotted mask - which is why
 * ConvertLengthToIpv4Mask / ConvertIpv4MaskToLength are imported.
 */
static ULONG
TrMaskLengthToMask(_In_ ULONG PrefixLength)
{
    if (PrefixLength == 0) {
        return 0;
    }
    if (PrefixLength >= 32) {
        return 0xFFFFFFFF;
    }
    return 0xFFFFFFFFu << (32 - PrefixLength);
}

static ULONG
TrMaskToLength(_In_ ULONG Mask)
{
    ULONG length = 0;
    ULONG bit;

    for (bit = 0; bit < 32; bit++) {
        if (Mask & (0x80000000u >> bit)) {
            length++;
        } else {
            break;
        }
    }
    return length;
}

/* ------------------------------------------------------------------ */
/* Registry read                                                     */
/* ------------------------------------------------------------------ */

/*
 * The values are read from the Tcpip\Parameters key (and its Interfaces subkey
 * for the per-adapter ones).
 * GAP: the mapping from registry name to NSI parameter.
 */
static NTSTATUS
TrLoadParameters(_Inout_ PTR_STATE State)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    HANDLE key = NULL;
    ULONG i;

    RtlInitUnicodeString(&keyName, (PWSTR)g_ParametersKey);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attributes))) {
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->ParameterCount; i++) {
        /* GAP: ZwQueryValueKey per name into State->Parameters[i].Value. */
        State->Parameters[i].Dirty = TRUE;
    }

    ZwClose(key);
    (VOID)g_InterfacesKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* NSI synchronisation                                               */
/* ------------------------------------------------------------------ */

/*
 * NSI is the live parameter store; the registry is the persisted copy. Pushing
 * the values in at stack start is what RtlInvokeStartRoutines is for.
 * GAP: the parameter identity NSI expects.
 */
static NTSTATUS
TrPushToNsi(_Inout_ PTR_STATE State)
{
    ULONG i;
    NTSTATUS status = STATUS_SUCCESS;

    for (i = 0; i < State->ParameterCount; i++) {
        if (!State->Parameters[i].Dirty) {
            continue;
        }
        /* GAP: build the NSI parameter block from the name and value. */
        status = NsiSetParameter(0, &State->Parameters[i], 1);
        if (NT_SUCCESS(status)) {
            State->Parameters[i].Dirty = FALSE;
        } else {
            break;
        }
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Change notification                                               */
/* ------------------------------------------------------------------ */

/*
 * A runtime registry edit takes effect because the key is watched rather than
 * polled.
 * GAP: the re-read policy and the coalescing window.
 */
static VOID
TrOnRegistryChange(_Inout_ PTR_STATE State)
{
    (VOID)TrLoadParameters(State);
    (VOID)TrPushToNsi(State);
}

/* ------------------------------------------------------------------ */
/* Registration                                                      */
/* ------------------------------------------------------------------ */

static NTSTATUS
TrRegister(_Inout_ PTR_STATE State)
{
    NTSTATUS status;

    status = NmrRegisterClient(State, State, &State->NmrClientHandle);
    if (!NT_SUCCESS(status)) {
        State->NmrClientHandle = NULL;
    }

    /* GAP: NsiRegisterLegacyHandler for the old parameter interface. */
    return status;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TrPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG i;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Tr, sizeof(g_Tr));
    KeInitializeSpinLock(&g_Tr.Lock);

    /* The carried parameter list, built from the strings above. */
    g_Tr.ParameterCount = 0;
    for (i = 0; i < sizeof(g_ParameterNames) / sizeof(g_ParameterNames[0]); i++) {
        g_Tr.Parameters[g_Tr.ParameterCount].Name = g_ParameterNames[i];
        g_Tr.Parameters[g_Tr.ParameterCount].Type = TrParamDword;
        g_Tr.ParameterCount++;
    }
    /* The two autoconfiguration entries are addresses, not plain numbers. */
    g_Tr.Parameters[g_Tr.ParameterCount - 2].Type = TrParamIpAddress;
    g_Tr.Parameters[g_Tr.ParameterCount - 1].Type = TrParamMask;

    status = IoCreateDevice(DriverObject, sizeof(TR_STATE), NULL,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Tr.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Tr;

    (VOID)TrRegister(&g_Tr);
    (VOID)TrLoadParameters(&g_Tr);
    (VOID)TrPushToNsi(&g_Tr);

    (VOID)&TrMaskLengthToMask;
    (VOID)&TrMaskToLength;
    (VOID)&TrOnRegistryChange;
    (VOID)NsiSetAllParameters;
    (VOID)NsiEnumerateObjectsAllParametersEx;
    (VOID)NsiClearPersistentSetting;
    (VOID)NmrClientAttachProvider;
    /* ZwNotifyChangeKey is imported by the original but not declared here; the
     * notification path above is the shape it drives. */
    (VOID)RtlIpv4AddressToStringW;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TrPassThrough;
    return STATUS_SUCCESS;
}
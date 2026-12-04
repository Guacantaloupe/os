/*
 * tdx.c — Clean-room C reimplementation of Microsoft's tdx.sys
 *           ("TDI Translation Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "TDI Translation Driver"; service group PNP_TDI.
 *    Four DLLs, 122 imports: ntoskrnl (93), NETIO (19), TDI.SYS (9), NDIS (1).
 * 2. What it does: TDI is the NT 4 transport interface. Since Vista the kernel
 *    network stack is WFP + NSI + NMR, but a lot of old interfaces (sockets,
 *    NetBIOS, RAS) still speak TDI. tdx translates: TDI upward, NMR/NSI downward.
 *    That is why it is BOTH an NMR provider and an NMR client - provider to what
 *    sits above it, client of the new transports below.
 * 3. The two halves of the import list make that explicit:
 *      TDI.SYS (9): TdiRegisterProvider, TdiRegisterDeviceObject,
 *          TdiRegisterNetAddress, TdiPnPPowerRequest, TdiMapUserRequest - the
 *          upward TDI face, including address registration and PnP power.
 *      NETIO (19): NmrRegisterProvider and NmrRegisterClient (both roles),
 *          NsiGetParameter / NsiSetAllParameters / NsiAllocateAndGetTable, the
 *          change-notification pair, and the MDL copy helpers.
 *    ntoskrnl (93) is I/O, MDL locking and security - note
 *    ObLogSecurityDescriptor/ObDereferenceSecurityDescriptor: TDI objects are
 *    audited through the reference monitor.
 * 4. Strings: \Device\Tdx and \DosDevices\Tcp are its own names, but
 *    \DEVICE\TCPIP_ and \DEVICE\TCPIP6_ are LEGACY ALL-CAPS device prefixes that
 *    some old programs hard-code, and tdx still answers to them.
 *    \Callback\AfdTdxCallback is the channel it shares with afd - afd's TDI
 *    requests come through here. TdxPrematureConnectIndDisabled disables
 *    "report the connection before it is really up", a switch that only exists
 *    because that used to cause false positives.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The TDI request to NMR call mapping table.
 *  - How TdiMapUserRequest is used.
 *  - The premature connect indication test.
 *  - NetAddress registration and binding semantics.
 *  - The audit event format.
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

/* TDI and NMR surfaces are absent from this header set; the TDI ones are kept as
 * opaque shapes because the request mapping itself is a gap. */
NTKERNELAPI NTSTATUS NTAPI TdiRegisterProvider(_In_ PVOID Provider, _In_ PVOID Characteristics);
NTKERNELAPI VOID NTAPI TdiDeregisterProvider(_In_ PVOID Provider);
NTKERNELAPI NTSTATUS NTAPI TdiRegisterDeviceObject(_In_ PDEVICE_OBJECT DeviceObject);
NTKERNELAPI NTSTATUS NTAPI TdiRegisterNetAddress(_In_ PVOID Address, _In_ PVOID DeviceObject);
NTKERNELAPI NTSTATUS NTAPI TdiDeregisterNetAddress(_In_ PVOID Address);
NTKERNELAPI NTSTATUS NTAPI NmrRegisterProvider(_In_ PVOID Characteristics, _In_ PVOID Context,
                                               _Out_ PVOID *Handle);
NTKERNELAPI NTSTATUS NTAPI NmrRegisterClient(_In_ PVOID Characteristics, _In_ PVOID Context,
                                             _Out_ PVOID *Handle);
NTKERNELAPI NTSTATUS NTAPI NsiGetParameter(_In_ ULONG Reserved, _In_ PVOID Parameter,
                                          _Out_ PVOID Buffer, _In_ ULONG Length);

#define TX_POOL_TAG 0x78647477u   /* 'wtdx' */
#define TX_MAX_ADDRESSES 32

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\Tdx";
static const WCHAR g_DosTcp[] = L"\\DosDevices\\Tcp";
static const WCHAR g_LegacyV4[] = L"\\DEVICE\\TCPIP_";
static const WCHAR g_LegacyV6[] = L"\\DEVICE\\TCPIP6_";
static const WCHAR g_CallbackName[] = L"\\Callback\\AfdTdxCallback";
static const WCHAR g_ValuePremature[] = L"TdxPrematureConnectIndDisabled";
static const WCHAR g_ValueDisabledComponents[] = L"DisabledComponents";
static const WCHAR g_ValueTcpipParams[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Tcpip\\Parameters";
static const WCHAR g_ValueTcpip6Params[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Tcpip6\\Parameters";

/* A TDI-side address binding. */
typedef struct _TX_ADDRESS {
    ULONG       AddressId;
    ULONG       InterfaceIndex;         /* NdisIfGetInterfaceIndexFromNetLuid */
    PVOID       DeviceObject;
    BOOLEAN     Registered;             /* TdiRegisterNetAddress */
    BOOLEAN     IsIpv6;
} TX_ADDRESS, *PTX_ADDRESS;

typedef struct _TX_STATE {
    PDEVICE_OBJECT  Self;
    PVOID           ProviderHandle;     /* NmrRegisterProvider */
    PVOID           ClientHandle;       /* NmrRegisterClient - it is both */
    PVOID           AfdCallback;        /* \Callback\AfdTdxCallback */
    KSPIN_LOCK      Lock;
    TX_ADDRESS      Addresses[TX_MAX_ADDRESSES];
    ULONG           AddressCount;
    ULONG           DisabledComponents; /* IPv6 component mask */
    BOOLEAN         PrematureConnectDisabled;
    EX_RUNDOWN_REF  Rundown;
} TX_STATE, *PTX_STATE;

static TX_STATE g_Tx;

/* ------------------------------------------------------------------ */
/* Both NMR roles at once                                            */
/* ------------------------------------------------------------------ */

/*
 * Registering as provider AND client in the same module is unusual and is exactly
 * what a translation layer has to do: it is the provider of the TDI face and the
 * client of the new transports.
 * GAP: what each characteristics block contains.
 */
static NTSTATUS
TxRegisterBoth(_Inout_ PTX_STATE State)
{
    NTSTATUS status;

    status = NmrRegisterProvider(State, State, &State->ProviderHandle);
    if (!NT_SUCCESS(status)) {
        State->ProviderHandle = NULL;
    }

    status = NmrRegisterClient(State, State, &State->ClientHandle);
    if (!NT_SUCCESS(status)) {
        State->ClientHandle = NULL;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Legacy device names                                              */
/* ------------------------------------------------------------------ */

/*
 * Some old programs address the transport by the hard-coded all-caps prefix
 * \DEVICE\TCPIP_ (or TCPIP6_). Those names still have to resolve, which is why
 * they are in the string table.
 * GAP: how the rewrite is performed and when.
 */
static BOOLEAN
TxIsLegacyName(_In_ PCUNICODE_STRING Name)
{
    UNICODE_STRING legacy4;
    UNICODE_STRING legacy6;

    if (Name == NULL || Name->Length == 0) {
        return FALSE;
    }
    RtlInitUnicodeString(&legacy4, (PWSTR)g_LegacyV4);
    RtlInitUnicodeString(&legacy6, (PWSTR)g_LegacyV6);

    if (RtlPrefixUnicodeString(&legacy4, Name, TRUE)) {
        return TRUE;
    }
    return RtlPrefixUnicodeString(&legacy6, Name, TRUE);
}

/* ------------------------------------------------------------------ */
/* Address registration                                             */
/* ------------------------------------------------------------------ */

/*
 * A TDI provider registers each bound address (TdiRegisterNetAddress); the
 * interface index comes from NDIS via the LUID.
 * GAP: the binding semantics and the address structure.
 */
static NTSTATUS
TxRegisterAddress(_Inout_ PTX_STATE State, _In_ ULONG InterfaceIndex, _In_ BOOLEAN IsIpv6)
{
    KIRQL irql;
    PTX_ADDRESS address;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->AddressCount >= TX_MAX_ADDRESSES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    address = &State->Addresses[State->AddressCount++];
    RtlZeroMemory(address, sizeof(*address));
    address->AddressId = State->AddressCount;
    address->InterfaceIndex = InterfaceIndex;
    address->IsIpv6 = IsIpv6;
    KeReleaseSpinLock(&State->Lock, irql);

    /* GAP: TdiRegisterNetAddress against the TDI provider. */
    address->Registered = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Premature connect indication                                     */
/* ------------------------------------------------------------------ */

/*
 * Reporting a connection as established before it really is would give an
 * application a handle it cannot use; TdxPrematureConnectIndDisabled suppresses
 * that. The switch exists because it used to happen.
 * GAP: the test that decides "premature".
 */
static BOOLEAN
TxMayIndicateConnect(_In_ PTX_STATE State, _In_ BOOLEAN ReallyConnected)
{
    if (State->PrematureConnectDisabled && !ReallyConnected) {
        return FALSE;
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* afd cooperation                                                   */
/* ------------------------------------------------------------------ */

/*
 * afd's TDI requests arrive through the callback object; the two drivers meet
 * there rather than calling each other directly.
 * GAP: the callback payload.
 */
static VOID
TxAfdCallbackRoutine(_In_opt_ PVOID Context, _In_opt_ PVOID Argument1, _In_opt_ PVOID Argument2)
{
    PTX_STATE state = (PTX_STATE)Context;

    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);

    if (state == NULL) {
        return;
    }
    /* GAP: translate the incoming AFD/TDI request. */
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TxDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PTX_STATE state = (PTX_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);

    UNREFERENCED_PARAMETER(stack);

    /* GAP: the TDI request set. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    (VOID)state;
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
TxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING dosTcp;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Tx, sizeof(g_Tx));
    KeInitializeSpinLock(&g_Tx.Lock);
    ExInitializeRundownProtection(&g_Tx.Rundown);
    g_Tx.PrematureConnectDisabled = TRUE;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dosTcp, (PWSTR)g_DosTcp);

    status = IoCreateDevice(DriverObject, sizeof(TX_STATE), &name,
                            FILE_DEVICE_TRANSPORT, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Tx.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Tx;
    (VOID)IoCreateSymbolicLink(&dosTcp, &name);

    (VOID)TxRegisterBoth(&g_Tx);
    (VOID)TxRegisterAddress(&g_Tx, 1, FALSE);

    (VOID)&TxIsLegacyName;
    (VOID)&TxMayIndicateConnect;
    (VOID)&TxAfdCallbackRoutine;
    (VOID)g_CallbackName;
    (VOID)g_ValuePremature;
    (VOID)g_ValueDisabledComponents;
    (VOID)g_ValueTcpipParams;
    (VOID)g_ValueTcpip6Params;
    (VOID)TdiRegisterDeviceObject;
    /* Imported by the original but undeclared here, so recorded rather than
     * stubbed with invented signatures:
     *   TdiPnPPowerRequest   - the TDI PnP power path
     *   TdiMapUserRequest    - mapping a user-mode request into a TDI one
     *   NsiSetAllParameters  - writing parameters back into NSI
     *   RtlCopyMdlToBuffer / RtlCopyBufferToMdl / RtlCopyMdlToMdl
     *       - the MDL copy helpers used to move data between the two worlds */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = TxDeviceControl;
    return STATUS_SUCCESS;
}
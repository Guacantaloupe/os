/*
 * netbios.c — Clean-room C reimplementation of Microsoft's netbios.sys
 *              ("NetBIOS interface driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NetBIOS interface driver"; service group
 *    NetBIOSGroup. Only TWO DLLs are imported - ntoskrnl (69) and TDI.SYS (2) -
 *    so this is an ADAPTER: NetBIOS semantics on one side, TDI on the other.
 *    .text is 28791 bytes.
 * 2. The hard problem is the LANA number. A NetBIOS program addresses a network
 *    adapter by a small integer (the LAN Adapter number), but modern machines have
 *    dynamic adapters - USB NICs, VPNs, container vNICs. The LanaMap and MaxLana
 *    strings in the table are exactly that mapping: a fixed LANA number resolved
 *    to whatever transport binding currently exists.
 * 3. Mechanism:
 *      TdiRegisterPnPHandlers / TdiDeregisterPnPHandlers - the ONLY two TDI
 *          imports: PnP handlers, so that when an adapter appears or disappears
 *          the LanaMap is rebuilt.
 *      IoBuildDeviceIoControlRequest + IoAllocateIrp + ZwCreateFile - the TDI
 *          requests themselves are built and sent from here.
 *      KeStackAttachProcess - NetBIOS buffers live in the CALLER's address space,
 *          so the I/O has to run in that process context.
 *      IoAllocateMdl / MmProbeAndLockPages - the user buffer is locked rather
 *          than copied.
 *      ProbeForRead/ProbeForWrite + ExGetPreviousMode + IoIs32bitProcess - an NCB
 *          has a different layout for 32- and 64-bit callers.
 *      IoAllocateWorkItem - completion is deferred off the dispatch path.
 * 4. Strings: \Device\Netbios is the device user mode opens, LanaMap and MaxLana
 *    are the mapping, IrpStackSize is raised because NetBIOS-to-TDI takes several
 *    layers, and Linkage is the standard TDI service binding key.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The LanaMap binary format and its registry location.
 *  - The NCB command to TDI request mapping table.
 *  - The remapping logic inside the PnP handlers.
 *  - The 32/64-bit NCB conversion.
 *  - The default maximum LANA count.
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
NTKERNELAPI NTSTATUS NTAPI TdiRegisterPnPHandlers(_In_ PVOID Handlers, _In_ ULONG Size);
NTKERNELAPI VOID NTAPI TdiDeregisterPnPHandlers(_In_ PVOID Handlers);
NTKERNELAPI VOID NTAPI KeStackAttachProcess(_In_ PVOID Process, _Out_ PVOID ApcState);
NTKERNELAPI VOID NTAPI KeUnstackDetachProcess(_In_ PVOID ApcState);
NTKERNELAPI PVOID NTAPI IoGetRequestorProcess(_In_ PIRP Irp);

#define NB_POOL_TAG 0x73626974u   /* 'tibs' */
#define NB_DEFAULT_MAX_LANA 16

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\Netbios";
static const WCHAR g_ValueLanaMap[] = L"LanaMap";
static const WCHAR g_ValueMaxLana[] = L"MaxLana";
static const WCHAR g_ValueIrpStackSize[] = L"IrpStackSize";
static const WCHAR g_ValueLinkage[] = L"Linkage";
static const WCHAR g_ValueParameters[] = L"Parameters";

/* The NCB commands, which is what the driver has to translate. */
typedef enum _NB_COMMAND {
    NbCall = 0x10,
    NbListen = 0x20,
    NbHangUp = 0x12,
    NbSend = 0x14,
    NbReceive = 0x15,
    NbReceiveAny = 0x16,
    NbChainSend = 0x17
} NB_COMMAND;

/* One LANA -> transport binding. The real table is a byte array in the registry. */
typedef struct _NB_LANA {
    ULONG       LanaNumber;
    ULONG       InterfaceIndex;
    UNICODE_STRING TransportDevice;     /* \Device\NetbiosSmb, ... */
    BOOLEAN     Active;
} NB_LANA, *PNB_LANA;

typedef struct _NB_STATE {
    PDEVICE_OBJECT  Self;
    ERESOURCE       LanaLock;
    EX_RUNDOWN_REF  Rundown;
    NB_LANA         Lanas[NB_DEFAULT_MAX_LANA];
    ULONG           LanaCount;
    ULONG           MaxLana;
    ULONG           IrpStackSize;
    KSPIN_LOCK      Lock;
} NB_STATE, *PNB_STATE;

static NB_STATE g_Nb;

/* ------------------------------------------------------------------ */
/* LanaMap                                                           */
/* ------------------------------------------------------------------ */

/*
 * Resolve an NCB's LANA number to the transport binding it currently refers to.
 * A LANA that maps to nothing is a "not found" for that session, not an error in
 * the driver.
 * GAP: the registry byte format of LanaMap.
 */
static PNB_LANA
NbLookupLana(_Inout_ PNB_STATE State, _In_ ULONG LanaNumber)
{
    ULONG i;

    for (i = 0; i < State->LanaCount; i++) {
        if (State->Lanas[i].LanaNumber == LanaNumber && State->Lanas[i].Active) {
            return &State->Lanas[i];
        }
    }
    (VOID)g_ValueLanaMap;
    return NULL;
}

static NTSTATUS
NbAddLana(_Inout_ PNB_STATE State, _In_ ULONG LanaNumber, _In_ ULONG InterfaceIndex)
{
    KIRQL irql;
    PNB_LANA lana;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->LanaCount >= State->MaxLana) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    lana = &State->Lanas[State->LanaCount++];
    RtlZeroMemory(lana, sizeof(*lana));
    lana->LanaNumber = LanaNumber;
    lana->InterfaceIndex = InterfaceIndex;
    lana->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* NCB translation                                                   */
/* ------------------------------------------------------------------ */

/*
 * Each NCB command becomes a different TDI request. The mapping table itself is
 * the gap; what is reproduced here is the classification.
 * GAP: the per-command TDI build calls.
 */
static NTSTATUS
NbTranslateNcb(_Inout_ PNB_STATE State, _In_ PNB_LANA Lana, _In_ UCHAR Command,
               _In_ PVOID Ncb, _In_ BOOLEAN CallerIs32Bit)
{
    UNREFERENCED_PARAMETER(State);
    UNREFERENCED_PARAMETER(Lana);
    UNREFERENCED_PARAMETER(Ncb);

    /* A 32-bit NCB has 32-bit pointer fields; the layout differs. */
    if (CallerIs32Bit) {
        /* GAP: the 32-to-64 NCB fixup. */
    }

    switch ((NB_COMMAND)Command) {
    case NbCall:
    case NbListen:
    case NbSend:
    case NbChainSend:
    case NbReceive:
    case NbReceiveAny:
    case NbHangUp:
        /* GAP: TdiBuildConnect / TdiBuildSend / TdiBuildReceive / TdiBuildDisconnect. */
        return STATUS_SUCCESS;
    default:
        return STATUS_INVALID_PARAMETER;
    }
}

/* ------------------------------------------------------------------ */
/* PnP handlers                                                      */
/* ------------------------------------------------------------------ */

/*
 * The only two TDI imports: when an adapter arrives or leaves, the LANA map is
 * rebuilt. Without this the map would rot as USB NICs and VPNs come and go.
 * GAP: what the handler structures contain and the remap policy.
 */
typedef struct _NB_PNP_HANDLERS {
    PVOID   AdapterArrival;
    PVOID   AdapterRemoval;
    PVOID   BindListChange;
} NB_PNP_HANDLERS, *PNB_PNP_HANDLERS;

static NTSTATUS
NbRegisterPnpHandlers(_Inout_ PNB_STATE State)
{
    static NB_PNP_HANDLERS handlers;

    RtlZeroMemory(&handlers, sizeof(handlers));
    UNREFERENCED_PARAMETER(State);
    return TdiRegisterPnPHandlers(&handlers, sizeof(handlers));
}

/* ------------------------------------------------------------------ */
/* Buffers                                                           */
/* ------------------------------------------------------------------ */

/*
 * NetBIOS buffers are user memory in the CALLER's address space, so the driver
 * has to attach to that process before touching them, and lock the pages rather
 * than copy.
 */
static NTSTATUS
NbLockUserBuffer(_In_ PIRP Irp, _In_ PVOID Buffer, _In_ ULONG Length, _Out_ PMDL *Mdl)
{
    PVOID process;
    PVOID apcState;
    PMDL mdl;

    process = IoGetRequestorProcess(Irp);
    if (process == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeStackAttachProcess(process, &apcState);
    mdl = IoAllocateMdl(Buffer, Length, FALSE, FALSE, NULL);
    if (mdl != NULL) {
        MmProbeAndLockPages(mdl, UserMode, IoReadAccess);
    }
    KeUnstackDetachProcess(&apcState);

    *Mdl = mdl;
    return (mdl != NULL) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NbDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PNB_STATE state = (PNB_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(stack);

    if (state == NULL) {
        status = STATUS_INVALID_PARAMETER;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
NbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nb, sizeof(g_Nb));
    KeInitializeSpinLock(&g_Nb.Lock);
    ExInitializeResourceLite(&g_Nb.LanaLock);
    ExInitializeRundownProtection(&g_Nb.Rundown);

    /* MaxLana and IrpStackSize come from Parameters; these are the defaults. */
    g_Nb.MaxLana = NB_DEFAULT_MAX_LANA;
    g_Nb.IrpStackSize = 12;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, sizeof(NB_STATE), &name,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nb.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Nb;

    (VOID)NbRegisterPnpHandlers(&g_Nb);
    (VOID)NbAddLana(&g_Nb, 0, 1);

    (VOID)&NbLookupLana;
    (VOID)&NbTranslateNcb;
    (VOID)&NbLockUserBuffer;
    (VOID)g_ValueLanaMap;
    (VOID)g_ValueMaxLana;
    (VOID)g_ValueIrpStackSize;
    (VOID)g_ValueLinkage;
    (VOID)g_ValueParameters;
    (VOID)IoBuildDeviceIoControlRequest;
    (VOID)ExGetPreviousMode;
    (VOID)IoIs32bitProcess;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = NbDeviceControl;
    return STATUS_SUCCESS;
}
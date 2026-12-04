/*
 * msrpc.c — Clean-room C reimplementation of Microsoft's msrpc.sys
 *            ("Kernel Remote Procedure Call Provider" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Kernel Remote Procedure Call Provider"; ONE imported
 *    DLL only (ntoskrnl). The string table is almost empty: "epmapper" and the name
 *    of a companion driver, krpcdd.sys.
 * 2. This driver supplies the kernel RPC API - NdrClientCall3,
 *    RpcBindingCreateW, MesEncodeDynBufferHandleCreate and the rest. Four drivers
 *    analysed here import it, and they all have the same problem:
 *      ksecdd   - SSPI calls must reach lsass.exe (lsasspirpc)
 *      tcpip    - some management interfaces
 *      dfsc     - DFS referrals come from the domain controller's Netlogon
 *      wfplwfs  - talking to the BFE service
 *    In every case a KERNEL component needs to call a USER-MODE service, and the
 *    only route is RPC (which itself rides on ALPC).
 * 3. Why only ntoskrnl is imported: the RPC runtime is self-contained. It needs
 *    pool, synchronisation and I/O, nothing from another driver.
 *    epmapper is the Endpoint Mapper - RPC's phone book. A client does not know
 *    which endpoint a service listens on, so it asks epmapper first. In kernel RPC
 *    the mapper lives in user-mode RpcSs.
 *    krpcdd.sys in the string table is the Kernel RPC Datagram Device, the
 *    companion that carries the datagrams - msrpc is the call framework, krpcdd the
 *    transport underneath it.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The binding handle internals.
 *  - NDR version negotiation.
 *  - The interface to krpcdd.
 *  - The exact epmapper query message.
 *  - The sync/async call state machine.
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
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define RP_POOL_TAG 0x7072736du   /* 'msrp' */
#define RP_MAX_BINDINGS 16

/* Observed strings. */
static const WCHAR g_Epmapper[] = L"epmapper";
static const WCHAR g_DatagramDriver[] = L"krpcdd.sys";

/* A binding: what a caller holds between Bind and Unbind. */
typedef enum _RP_BINDING_STATE {
    RpStateCreated = 0,
    RpStateLocating,            /* asking epmapper which endpoint to use */
    RpStateBound,
    RpStateCalled,
    RpStateFreed
} RP_BINDING_STATE;

typedef struct _RP_BINDING {
    ULONG           BindingId;
    RP_BINDING_STATE State;
    GUID            InterfaceId;
    ULONG           EndpointNumber;      /* what epmapper answered */
    ULONG           ProtocolSequence;    /* ncacn_np, ncacn_ip_tcp, ... */
    BOOLEAN         Async;               /* Ndr64AsyncClientCall vs NdrClientCall3 */
    BOOLEAN         Ndr64;               /* 64-bit transfer syntax */
} RP_BINDING, *PRP_BINDING;

typedef struct _RP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    RP_BINDING      Bindings[RP_MAX_BINDINGS];
    ULONG           BindingCount;
    ULONG           NextBindingId;
    ULONG           MapperQueries;
    BOOLEAN         DatagramPathReady;   /* krpcdd attached */
    EX_RUNDOWN_REF  Rundown;
} RP_STATE, *PRP_STATE;

static RP_STATE g_Rp;

/* ------------------------------------------------------------------ */
/* Endpoint resolution                                               */
/* ------------------------------------------------------------------ */

/*
 * Before anything can be called, the endpoint has to be found: that is the
 * epmapper query. Without it a binding knows its interface id but not where to send.
 * GAP: the query message and how the answer is cached.
 */
static NTSTATUS
RpLocateEndpoint(_Inout_ PRP_STATE State, _Inout_ PRP_BINDING Binding)
{
    if (!State->DatagramPathReady) {
        return STATUS_NOT_FOUND;        /* no transport yet */
    }

    State->MapperQueries++;
    Binding->State = RpStateLocating;

    (VOID)g_Epmapper;
    (VOID)g_DatagramDriver;

    /* GAP: the epmapper lookup, then */
    Binding->EndpointNumber = 0;
    Binding->State = RpStateBound;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Bind / call / free                                                */
/* ------------------------------------------------------------------ */

static NTSTATUS
RpCreateBinding(_Inout_ PRP_STATE State, _In_ const GUID *InterfaceId,
                _In_ ULONG ProtocolSequence, _In_ BOOLEAN Async, _Out_ PRP_BINDING *Created)
{
    KIRQL irql;
    PRP_BINDING binding;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->BindingCount >= RP_MAX_BINDINGS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    binding = &State->Bindings[State->BindingCount++];
    RtlZeroMemory(binding, sizeof(*binding));
    binding->BindingId = ++State->NextBindingId;
    binding->State = RpStateCreated;
    binding->InterfaceId = *InterfaceId;
    binding->ProtocolSequence = ProtocolSequence;
    binding->Async = Async;
    binding->Ndr64 = TRUE;              /* tcpip imports the Ndr64 variant */
    KeReleaseSpinLock(&State->Lock, irql);

    *Created = binding;
    return STATUS_SUCCESS;
}

static NTSTATUS
RpBind(_Inout_ PRP_STATE State, _Inout_ PRP_BINDING Binding)
{
    if (Binding == NULL || Binding->State == RpStateFreed) {
        return STATUS_INVALID_PARAMETER;
    }
    return RpLocateEndpoint(State, Binding);
}

/*
 * A call is synchronous (NdrClientCall3) or asynchronous (Ndr64AsyncClientCall).
 * tcpip imports the async one, which matters because a network management call may
 * take long enough that blocking a kernel thread is unacceptable.
 */
static NTSTATUS
RpInvoke(_In_ PRP_STATE State, _Inout_ PRP_BINDING Binding)
{
    if (Binding == NULL || Binding->State != RpStateBound) {
        return STATUS_INVALID_PARAMETER;
    }

    Binding->State = RpStateCalled;

    /* GAP: NDR marshalling of the arguments and the actual send through krpcdd. */
    UNREFERENCED_PARAMETER(State);
    return STATUS_SUCCESS;
}

static VOID
RpFreeBinding(_Inout_ PRP_BINDING Binding)
{
    if (Binding != NULL) {
        Binding->State = RpStateFreed;
    }
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
RpDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the kernel RPC device IOCTL set. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
RpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    PRP_BINDING binding = NULL;
    GUID sampleInterface;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rp, sizeof(g_Rp));
    KeInitializeSpinLock(&g_Rp.Lock);
    ExInitializeRundownProtection(&g_Rp.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rp.Self = deviceObject;

    /* The datagram path is not up until krpcdd is attached; until then a bind
     * fails honestly with NOT_FOUND rather than pretending to work. */
    g_Rp.DatagramPathReady = FALSE;

    RtlZeroMemory(&sampleInterface, sizeof(sampleInterface));
    if (NT_SUCCESS(RpCreateBinding(&g_Rp, &sampleInterface, 0, TRUE, &binding))) {
        (VOID)RpBind(&g_Rp, binding);
        (VOID)RpInvoke(&g_Rp, binding);
        RpFreeBinding(binding);
    }

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = RpDeviceControl;
    return STATUS_SUCCESS;
}
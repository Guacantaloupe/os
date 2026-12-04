/*
 * tcpip.c — Clean-room C reimplementation of Microsoft's tcpip.sys
 *            ("TCP/IP Driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "TCP/IP Driver"; INF nettcpip.inf, class NetTrans.
 *    818 imports across NINE DLLs - the largest import surface in this project:
 *    ntoskrnl 356, NETIO 322, fwpkclnt 54, NDIS 50, cng 15, msrpc 11, ksecdd 7,
 *    FLTMGR 2, HAL 1. .text VirtualSize is 1944613 bytes, also the largest.
 * 2. Mechanism:
 *      NETIO (322) plus fwpkclnt (54) - essentially the whole Windows Filtering
 *          Platform: FwpmEngineOpen0, FwpmBfeStateSubscribeChangesWithoutDevice0,
 *          FwpmSecureSocketAddAsync0 and the Fwpp* stream helpers. In this driver
 *          the firewall is not a layer on top, it is the same code.
 *      NDIS (50) - NBL clone, fragment and direct-OID paths. Note the string
 *          "IPv4/IPv6 NBLs treated as non-prevalidated": a buffer that a lower
 *          layer has already validated is flagged so the check is not repeated.
 *      ksecdd (7) AcceptSecurityContext / InitializeSecurityContextW /
 *          AcquireCredentialsHandleW plus cng (15) BCryptEncrypt/Decrypt and
 *          GenerateSymmetricKey - IPsec (IKE and ESP) is built in.
 *      msrpc (11) NdrClientCall3 / MesEncodeDynBufferHandleCreate - some
 *          management paths are RPC calls from inside the kernel.
 *      FLTMGR (2) FltGetFileNameInformationUnsafe - used to classify traffic by
 *          the file behind it.
 *    Strings show what is modern here: QUIC is compiled INTO tcpip ("QUIC Worker
 *    Operations Queued/sec", "Total stateless reset packets sent"), congestion
 *    control is pluggable (CongestionAlgorithm, CongestionLimitedBytes), and
 *    network compartments carry a CompartmentGuid.
 * 3. Skeleton-level: 1.85 MiB reduced to the trunk.
 *
 * Documented gaps (marked inline):
 *  - The TCP state machine and the congestion control implementations.
 *  - The WFP callout registry.
 *  - The QUIC worker model and connection table.
 *  - Where IPsec policy is applied.
 *  - The NBL prevalidation flag bit.
 *  - The compartment routing table layout.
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
/* NETIO/NDIS/cng/ksecdd entry points absent from this header set. */
NTKERNELAPI PVOID NTAPI FeGetWfpGlobalPtr(VOID);
NTKERNELAPI NTSTATUS NTAPI FwpmBfeStateSubscribeChangesWithoutDevice0(_In_ PVOID Callback,
                                                            _In_opt_ PVOID Context,
                                                            _Out_ PVOID *Subscription);
NTKERNELAPI PVOID NTAPI NdisAllocateCloneNetBufferList(_In_ PVOID Source,
                                                      _In_opt_ PVOID Pool,
                                                      _In_opt_ PVOID AllocateClone
                                                      , _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptGenerateSymmetricKey(_In_ PVOID Algorithm,
                                                       _Out_ PVOID *Key,
                                                       _In_opt_ PUCHAR Object,
                                                       _In_ ULONG ObjectLength,
                                                       _In_ PUCHAR Secret,
                                                       _In_ ULONG SecretLength,
                                                       _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI AcceptSecurityContext(_In_opt_ PVOID Credential,
                                                    _In_opt_ PVOID Context,
                                                    _In_opt_ PVOID Input,
                                                    _In_ ULONG Flags,
                                                    _Out_ PVOID NewContext);
NTKERNELAPI VOID NTAPI NdrClientCall3(VOID);
NTKERNELAPI PVOID NTAPI FltGetFileNameInformationUnsafe(_In_ PVOID FileObject,
                                                        _In_opt_ PVOID Instance,
                                                        _In_ ULONG Flags);

/* FWP client surface (fwpkclnt.h is absent here). */
NTKERNELAPI NTSTATUS NTAPI FwpmEngineOpen0(_In_opt_ PCWSTR ServerName,
                                           _In_ ULONG AuthnService,
                                           _In_opt_ PVOID AuthIdentity,
                                           _In_opt_ PVOID Session,
                                           _Out_ PVOID *EngineHandle);

#define TI_POOL_TAG 0x70696374u   /* 'tcip' */
#define TI_MAX_COMPARTMENTS 16
#define TI_MAX_ALGORITHMS 8

/* Observed strings / counters. */
static const WCHAR g_CounterQuicConnQueued[] = L"QUIC Connection Operations Queued";
static const WCHAR g_CounterQuicWorkerQueued[] = L"QUIC Worker Operations Queued/sec";
static const WCHAR g_CounterStatelessReset[] = L"Total stateless reset packets sent";
static const WCHAR g_ValueCongestion[] = L"CongestionAlgorithm";
static const WCHAR g_CounterCongestionLimited[] = L"CongestionLimitedBytes";
static const WCHAR g_ValueCompartmentGuid[] = L"CompartmentGuid";
static const WCHAR g_FlagNonPrevalidated[] = L"IPv4 NBLs treated as non-prevalidated";

/* Pluggable congestion control, which is what the two strings imply. */
typedef struct _TI_CONGESTION_OPS {
    PCWSTR  Name;                       /* CongestionAlgorithm */
    ULONG   InitialWindow;
    ULONG   (*OnAck)(_In_ PVOID Context, _In_ ULONG BytesAcked);
    VOID    (*OnLoss)(_In_ PVOID Context);
} TI_CONGESTION_OPS, *PTI_CONGESTION_OPS;

typedef struct _TI_COMPARTMENT {
    GUID        Id;                     /* CompartmentGuid */
    ULONG       Index;
    LIST_ENTRY  Routes;                 /* compartment route set */
    BOOLEAN     IpV6;
} TI_COMPARTMENT, *PTI_COMPARTMENT;

/* QUIC lives inside this driver, which is why the counters are here. */
typedef struct _TI_QUIC_WORKER {
    LONG    QueuedConnections;
    LONG    QueuedOperations;
    ULONG64 StatelessResetsSent;
    LIST_ENTRY Connections;
} TI_QUIC_WORKER, *PTI_QUIC_WORKER;

typedef struct _TI_STATE {
    PDEVICE_OBJECT      Self;
    PVOID               WfpEngine;
    KSPIN_LOCK          Lock;
    TI_COMPARTMENT      Compartments[TI_MAX_COMPARTMENTS];
    ULONG               CompartmentCount;
    TI_CONGESTION_OPS   Algorithms[TI_MAX_ALGORITHMS];
    ULONG               AlgorithmCount;
    TI_QUIC_WORKER      Quic;
    BOOLEAN             IpsecEstablished;   /* SSPI via ksecdd */
    BOOLEAN             NameNonPrevalidatedNbl;
} TI_STATE, *PTI_STATE;

static TI_STATE g_Ti;

/* ------------------------------------------------------------------ */
/* Compartments                                                      */
/* ------------------------------------------------------------------ */

/*
 * A network compartment is an isolated routing context (used by containers and
 * by per-app VPN). Each carries its own GUID and route set.
 * GAP: the routing table layout.
 */
static NTSTATUS
TiCreateCompartment(_Inout_ PTI_STATE State, _In_ const GUID *Id, _In_ BOOLEAN IpV6)
{
    KIRQL irql;
    PTI_COMPARTMENT entry;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->CompartmentCount >= TI_MAX_COMPARTMENTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Compartments[State->CompartmentCount];
    entry->Id = *Id;
    entry->Index = State->CompartmentCount;
    entry->IpV6 = IpV6;
    InitializeListHead(&entry->Routes);
    State->CompartmentCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueCompartmentGuid;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Congestion control registration                                    */
/* ------------------------------------------------------------------ */

/*
 * The algorithm is pluggable, which the two counter strings imply.
 * GAP: the algorithm implementations themselves and how one is selected per
 * connection.
 */
static NTSTATUS
TiRegisterCongestionAlgorithm(_Inout_ PTI_STATE State, _In_ PCWSTR Name,
                              _In_ ULONG InitialWindow,
                              _In_ ULONG (*OnAck)(_In_ PVOID, _In_ ULONG),
                              _In_ VOID (*OnLoss)(_In_ PVOID))
{
    KIRQL irql;
    PTI_CONGESTION_OPS ops;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->AlgorithmCount >= TI_MAX_ALGORITHMS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ops = &State->Algorithms[State->AlgorithmCount++];
    ops->Name = Name;
    ops->InitialWindow = InitialWindow;
    ops->OnAck = OnAck;
    ops->OnLoss = OnLoss;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueCongestion;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* QUIC (in-kernel)                                                  */
/* ------------------------------------------------------------------ */

/*
 * The QUIC transport runs as worker operations inside tcpip, and stateless
 * resets are counted here.
 * GAP: the worker model and the connection table.
 */
static VOID
TiQuicAccountStatelessReset(_Inout_ PTI_STATE State)
{
    InterlockedIncrement64((PLONG64)&State->Quic.StatelessResetsSent);
    (VOID)g_CounterStatelessReset;
    (VOID)g_CounterQuicConnQueued;
    (VOID)g_CounterQuicWorkerQueued;
    (VOID)g_CounterCongestionLimited;
}

/* ------------------------------------------------------------------ */
/* WFP and NBL prevalidation                                         */
/* ------------------------------------------------------------------ */

/*
 * The firewall engine is opened from inside the stack, and a buffer that a lower
 * layer already validated is flagged so the check is skipped.
 * GAP: the callout registry and the actual flag bit.
 */
static NTSTATUS
TiInitializeWfp(_Inout_ PTI_STATE State)
{
    NTSTATUS status;

    status = FwpmEngineOpen0(NULL, 0, NULL, NULL, &State->WfpEngine);
    if (!NT_SUCCESS(status)) {
        State->WfpEngine = NULL;
    }
    return status;
}

static BOOLEAN
TiNblPrevalidated(_In_ PTI_STATE State)
{
    (VOID)g_FlagNonPrevalidated;
    return State->NameNonPrevalidatedNbl;
}

/* ------------------------------------------------------------------ */
/* IPsec                                                             */
/* ------------------------------------------------------------------ */

/*
 * IPsec uses ksecdd's SSPI plus cng for the bulk cipher, which is why both DLLs
 * are imported.
 * GAP: the policy application point and the SA database.
 */
static NTSTATUS
TiEstablishIpsec(_Inout_ PTI_STATE State)
{
    /* GAP: AcquireCredentialsHandleW -> InitializeSecurityContextW, then
     * BCryptGenerateSymmetricKey for the ESP cipher. */
    State->IpsecEstablished = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TiDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the tcpip IOCTL set (route, interface, compartment management). */
    Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_DEVICE_REQUEST;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    GUID defaultCompartment;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ti, sizeof(g_Ti));
    KeInitializeSpinLock(&g_Ti.Lock);
    InitializeListHead(&g_Ti.Quic.Connections);

    status = IoCreateDevice(DriverObject, sizeof(TI_STATE), NULL,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ti.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Ti;

    (VOID)TiInitializeWfp(&g_Ti);

    /* The default compartment always exists. */
    RtlZeroMemory(&defaultCompartment, sizeof(defaultCompartment));
    (VOID)TiCreateCompartment(&g_Ti, &defaultCompartment, FALSE);

    (VOID)TiEstablishIpsec(&g_Ti);

    (VOID)&TiRegisterCongestionAlgorithm;
    (VOID)&TiQuicAccountStatelessReset;
    (VOID)&TiNblPrevalidated;
    (VOID)FeGetWfpGlobalPtr;
    (VOID)FwpmBfeStateSubscribeChangesWithoutDevice0;
    (VOID)NdisAllocateCloneNetBufferList;
    (VOID)BCryptGenerateSymmetricKey;
    (VOID)AcceptSecurityContext;
    (VOID)NdrClientCall3;
    (VOID)FltGetFileNameInformationUnsafe;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TiDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TiDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = TiDeviceControl;
    return STATUS_SUCCESS;
}
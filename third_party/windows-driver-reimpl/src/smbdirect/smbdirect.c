/*
 * smbdirect.c — Clean-room C reimplementation of Microsoft's smbdirect.sys
 *                ("SMB Network Direct Driver", 268 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "SMB Network Direct Driver"; only TWO imports - ntoskrnl and NETIO. The string table is a family of Ndk* function names plus the low-non-paged-pool
 *    kernel event.
 * 2. Those Ndk names are Network Direct Kernel, the kernel-side RDMA API: NdkCreatePd, NdkCreateQp, NdkCreateMr, NdkCreateConnector and NdkInitializeFastRegisterMr. Protection
 *    domain, queue pair, memory region - the three objects RDMA programming is made of.
 * 3. So this driver implements SMB Direct by being an NDK client, which finally explains where srvnet's RdmaSmb devices come from: srvnet abstracts the transport, this maps SMB
 *    I/O onto RDMA queues, NDK provides the kernel API, and ibbus or a RoCE driver talks to the NIC. Four layers, and this is the one that does the mapping.
 * 4. The three objects each answer one need. A protection domain isolates a set of RDMA resources so only its own QPs and MRs may touch each other - essential because RDMA
 *    reads and writes memory with no CPU involvement. A memory region is registered for the NIC, which means pinning pages and building IOMMU mappings, and that is expensive,
 *    which is why fast registration exists to reuse regions rather than re-register per I/O. A queue pair is a send queue plus a receive queue, structurally the same as
 *    NVMe's.
 * 5. LowNonPagedPoolCondition is the revealing one: RDMA memory must be non-paged because the NIC cannot wait for a page fault, so running out of non-paged pool is fatal to the
 *    transport. Listening for that event lets the driver stop registering and refuse new connections before it fails outright. And it names the real cost of zero copy -
 *    performance bought by locking memory, so RDMA consumes scarce non-paged pool rather than bandwidth.
 * 6. SMB's transports are now complete: TCP through tcpip and TDI/WSK, RDMA through this driver and NDK, and QUIC through MsQuic - all three abstracted by srvnet as one
 *    transport interface, with the client supporting the first two.
 * 7. The three costs of zero copy deserve recording because RDMA is sold as free performance: locked memory, registration overhead and object lifecycle complexity. It pays
 *    off for large, frequent, long-lived transfers like storage traffic and loses for small ones like RPC. Optimisation with a domain of validity, as per-CPU queues only win
 *    under high concurrency - and every optimisation in this project has the same shape: it is slower outside its premise.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full NDK interface.
 *  - The QP state machine.
 *  - MR registration policy.
 *  - The srvnet interface.
 *  - Error handling.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define SD_POOL_TAG 0x64627373u   /* 'ssbd' */
#define SD_MAX_QP 4
#define SD_MAX_MR 8

/* Observed strings: the NDK API this driver lives on. */
static const WCHAR g_DeviceName[] = L"\\Device\\SmbDirect";
static const WCHAR g_LowNonPaged[] = L"\\KernelObjects\\LowNonPagedPoolCondition";
static const WCHAR g_NdkCreatePd[] = L"NdkCreatePd";
static const WCHAR g_NdkCreateQp[] = L"NdkCreateQp";
static const WCHAR g_NdkCreateConnector[] = L"NdkCreateConnector";
static const WCHAR g_NdkCreateMr[] = L"NdkCreateMr";
static const WCHAR g_NdkFastRegisterMr[] = L"NdkInitializeFastRegisterMr";

/* The three RDMA objects, each answering one need. */
typedef struct _SD_PD {
    ULONG       PdId;
    ULONG       QpCount;
    ULONG       MrCount;
    BOOLEAN     Active;
} SD_PD, *PSD_PD;

typedef struct _SD_QP {
    ULONG       QpId;
    ULONG       PdId;               /* a QP may only touch its own domain */
    ULONG64     Sends;
    ULONG64     Receives;
    ULONG       Depth;
    BOOLEAN     Connected;
} SD_QP, *PSD_QP;

typedef struct _SD_MR {
    ULONG       MrId;
    ULONG       PdId;
    ULONG64     Length;
    ULONG       Registrations;      /* registration is expensive; reuse it */
    BOOLEAN     FastRegistered;     /* the cheat that makes it affordable */
    BOOLEAN     Valid;
} SD_MR, *PSD_MR;

typedef struct _SD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SD_PD           Pd;
    SD_QP           Qps[SD_MAX_QP];
    ULONG           QpCount;
    SD_MR           Mrs[SD_MAX_MR];
    ULONG           MrCount;
    ULONG           FastRegistrations;
    ULONG           PoolPressureRefusals;
    ULONG           CrossDomainRefusals;
    ULONG64         BytesSent;
    ULONG64         BytesReceived;
    BOOLEAN         PoolPressure;
    EX_RUNDOWN_REF  Rundown;
} SD_STATE, *PSD_STATE;

static SD_STATE g_Sd;

/* ------------------------------------------------------------------ */
/* Protection domain and queues                                      */
/* ------------------------------------------------------------------ */

/*
 * The domain is the isolation boundary: with no CPU involvement in a transfer, the only thing preventing a queue from touching another application's memory is that the memory
 * and the queue belong to different domains.
 * GAP: the NDK object creation and the provider underneath (ibbus or RoCE).
 */
static NTSTATUS
SdCreatePd(_Inout_ PSD_STATE State, _Out_ PULONG PdId)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->Pd.Active) {
        /* One domain per driver instance: a second would need its own isolation context. */
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_UNSUCCESSFUL;
    }
    State->Pd.PdId = 1;
    State->Pd.Active = TRUE;
    *PdId = State->Pd.PdId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_NdkCreatePd;
    return STATUS_SUCCESS;
}

static NTSTATUS
SdCreateQp(_Inout_ PSD_STATE State, _In_ ULONG PdId, _In_ ULONG Depth, _Out_ PULONG QpId)
{
    KIRQL irql;
    PSD_QP qp;

    if (Depth == 0 || !State->Pd.Active || State->Pd.PdId != PdId) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->QpCount >= SD_MAX_QP) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    qp = &State->Qps[State->QpCount++];
    RtlZeroMemory(qp, sizeof(*qp));
    qp->QpId = State->QpCount;
    qp->PdId = PdId;
    qp->Depth = Depth;
    State->Pd.QpCount++;
    *QpId = qp->QpId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_NdkCreateQp;
    (VOID)g_NdkCreateConnector;
    (VOID)g_DeviceName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Memory regions                                                    */
/* ------------------------------------------------------------------ */

/*
 * Registration pins pages and builds IOMMU mappings, so it is expensive; fast registration reuses an existing region instead of paying that per transfer. And because the
 * memory must be non-paged, the low-non-paged-pool event is what tells the driver to stop rather than fail later.
 */
static NTSTATUS
SdRegisterMr(_Inout_ PSD_STATE State, _In_ ULONG PdId, _In_ ULONG64 Length,
             _In_ BOOLEAN FastPath, _Out_ PULONG MrId)
{
    KIRQL irql;
    PSD_MR mr;

    if (Length == 0 || !State->Pd.Active || State->Pd.PdId != PdId) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->PoolPressure) {
        /* Non-paged pool is short: refuse rather than fail halfway through pinning. */
        State->PoolPressureRefusals++;
        (VOID)g_LowNonPaged;
        return STATUS_DEVICE_BUSY;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    /* Reuse a fast-registered region of the same size before creating another. */
    if (FastPath) {
        for (ULONG i = 0; i < State->MrCount; i++) {
            if (State->Mrs[i].FastRegistered && State->Mrs[i].Length >= Length && State->Mrs[i].Valid) {
                State->Mrs[i].Registrations++;
                State->FastRegistrations++;
                *MrId = State->Mrs[i].MrId;
                KeReleaseSpinLock(&State->Lock, irql);
                (VOID)g_NdkFastRegisterMr;
                return STATUS_SUCCESS;
            }
        }
    }
    if (State->MrCount >= SD_MAX_MR) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mr = &State->Mrs[State->MrCount++];
    RtlZeroMemory(mr, sizeof(*mr));
    mr->MrId = State->MrCount;
    mr->PdId = PdId;
    mr->Length = Length;
    mr->Registrations = 1;
    mr->FastRegistered = FastPath;
    mr->Valid = TRUE;
    State->Pd.MrCount++;
    *MrId = mr->MrId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_NdkCreateMr;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Data path                                                         */
/* ------------------------------------------------------------------ */

/*
 * A transfer names a queue pair and a memory region, and both must belong to the same domain - the check is the isolation boundary in action.
 */
static NTSTATUS
SdTransfer(_Inout_ PSD_STATE State, _In_ ULONG QpId, _In_ ULONG MrId, _In_ ULONG64 Length,
           _In_ BOOLEAN Send)
{
    PSD_QP qp = NULL;
    PSD_MR mr = NULL;
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->QpCount; i++) {
        if (State->Qps[i].QpId == QpId) {
            qp = &State->Qps[i];
            break;
        }
    }
    for (i = 0; i < State->MrCount; i++) {
        if (State->Mrs[i].MrId == MrId) {
            mr = &State->Mrs[i];
            break;
        }
    }
    if (qp == NULL || mr == NULL || !mr->Valid) {
        return STATUS_INVALID_PARAMETER;
    }
    if (qp->PdId != mr->PdId) {
        /* The isolation boundary: this is the whole reason domains exist. */
        State->CrossDomainRefusals++;
        return STATUS_UNSUCCESSFUL;
    }

    if (Send) {
        qp->Sends++;
        State->BytesSent += Length;
    } else {
        qp->Receives++;
        State->BytesReceived += Length;
    }
    return STATUS_SUCCESS;
}

/*
 * The event that names zero copy's real cost: non-paged pool, not bandwidth.
 */
static VOID
SdOnPoolPressure(_Inout_ PSD_STATE State, _In_ BOOLEAN Low)
{
    State->PoolPressure = Low;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
SdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG pdId = 0;
    ULONG qpId = 0;
    ULONG mrA = 0;
    ULONG mrB = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sd, sizeof(g_Sd));
    KeInitializeSpinLock(&g_Sd.Lock);
    ExInitializeRundownProtection(&g_Sd.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sd.Self = deviceObject;

    /* A domain, a queue pair, a fast-registered region, one transfer, then pool pressure refuses a new registration. */
    (VOID)SdCreatePd(&g_Sd, &pdId);
    (VOID)SdCreateQp(&g_Sd, pdId, 64, &qpId);
    (VOID)SdRegisterMr(&g_Sd, pdId, 1048576, TRUE, &mrA);
    (VOID)SdRegisterMr(&g_Sd, pdId, 4096, TRUE, &mrB);   /* reuses the big region */
    (VOID)SdTransfer(&g_Sd, qpId, mrA, 1048576, FALSE);
    SdOnPoolPressure(&g_Sd, TRUE);
    (VOID)SdRegisterMr(&g_Sd, pdId, 8192, FALSE, &mrB);   /* refused: pool pressure */

    /* The NDK calls, the provider beneath and the QP state machine are GAPs: the Network Direct headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SdPassThrough;
    return STATUS_SUCCESS;
}
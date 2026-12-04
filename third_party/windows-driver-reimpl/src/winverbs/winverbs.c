/*
 * winverbs.c — Clean-room C reimplementation of Microsoft's winverbs.sys
 *               ("Kernel WinVerbs")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Kernel WinVerbs"; two DLLs - ntoskrnl and WDFLDR
 *    (KMDF).
 * 2. RDMA (Remote Direct Memory Access) lets one machine read and write another
 *    machine's memory without involving either CPU or kernel. Applications use it
 *    through the verbs API: create a queue pair, register memory, post sends and
 *    receives. WinVerbs is the KERNEL implementation of those verbs.
 *    The string table names the hardware, and it is not Microsoft's own stack:
 *      mlx4_bus  Mellanox ConnectX-3. busy_wait_behavior, ModeFlags and
 *                RandomQpnAllocation under its Parameters key are that driver's
 *                tuning knobs.
 *      Winof     Windows OpenFabrics. This driver is part of the WinOF port of the
 *                OpenFabrics stack, which Microsoft took into the system.
 * 3. The SDDL is the most unusual in this project:
 *      D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)
 *    SYSTEM full control, Administrators read/write/execute, but EVERYONE gets
 *    read+write and RESTRICTED CODE gets read. Everyone-with-write appears in no
 *    other driver analysed here, and it is deliberate: RDMA verbs devices must be
 *    openable by ordinary user processes, because the typical RDMA consumer - HPC,
 *    databases, storage services - does not run as administrator.
 * 4. The verbs objects it has to implement are PD (protection domain), MR (memory
 *    region, with lkey and rkey), QP (queue pair, with its RESET-INIT-RTR-RTS state
 *    machine) and CQ (completion queue). RandomQpnAllocation is worth noting: random
 *    QP numbers matter in multi-tenant settings, where sequential numbering would
 *    invite collisions and information leaks.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The verbs object structures and lifetimes.
 *  - The QP state machine implementation.
 *  - The interface to mlx4_bus.
 *  - What ModeFlags and busy_wait_behavior mean.
 *  - The user-mode ABI.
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

#define WV_POOL_TAG 0x76777677u   /* 'vwvv' */
#define WV_MAX_QP 16

/* Observed strings. */
static const WCHAR g_Mlx4Parameters[] =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\SERVICES\\mlx4_bus\\Parameters\\";
static const WCHAR g_ValueBusyWait[] = L"busy_wait_behavior";
static const WCHAR g_ValueModeFlags[] = L"ModeFlags";
static const WCHAR g_ValueRandomQpn[] = L"RandomQpnAllocation";
static const WCHAR g_WinofKey[] = L"\\REGISTRY\\MACHINE\\SOFTWARE\\Winof\\";
static const WCHAR g_Sddl[] =
    L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)";

/* The QP state machine. Each transition needs the previous state to be right. */
typedef enum _WV_QP_STATE {
    WvQpReset = 0,
    WvQpInit,
    WvQpRtr,                    /* ready to receive */
    WvQpRts,                    /* ready to send */
    WvQpError
} WV_QP_STATE;

/* A registered memory region. The keys are what the hardware checks. */
typedef struct _WV_MR {
    ULONG64 VirtualAddress;
    ULONG64 Length;
    ULONG   Lkey;               /* local key */
    ULONG   Rkey;               /* remote key: the one sent to the peer */
    BOOLEAN Registered;
} WV_MR, *PWV_MR;

typedef struct _WV_QP {
    ULONG       Qpn;            /* queue pair number: random by policy */
    WV_QP_STATE State;
    ULONG       ProtectionDomain;
    ULONG       SendQueueDepth;
    ULONG       RecvQueueDepth;
    ULONG       PostsSent;
    BOOLEAN     InUse;
} WV_QP, *PWV_QP;

typedef struct _WV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WV_QP           Qps[WV_MAX_QP];
    ULONG           QpCount;
    ULONG           NextProtectionDomain;
    WV_MR           MemoryRegions[WV_MAX_QP];
    ULONG           MrCount;
    ULONG           RandomQpn;
    ULONG           BusyWaitBehavior;
    ULONG           ModeFlags;
    EX_RUNDOWN_REF  Rundown;
} WV_STATE, *PWV_STATE;

static WV_STATE g_Wv;

/* ------------------------------------------------------------------ */
/* Queue pairs                                                       */
/* ------------------------------------------------------------------ */

/*
 * QPNs are randomised when the policy says so: sequential numbers in a multi-tenant
 * system invite collisions across containers and, worse, let one tenant guess
 * another's identifier.
 * GAP: the real random source and the range.
 */
static ULONG
WvAllocateQpn(_In_ PWV_STATE State)
{
    ULONG candidate;

    if (State->RandomQpn) {
        /* A cheap deterministic stand-in; the original draws from a proper source. */
        candidate = 0x100 + ((State->QpCount + 1) * 2654435761u) % 0xEFF;
    } else {
        candidate = 0x100 + State->QpCount;
    }
    return candidate;
}

static NTSTATUS
WvCreateQp(_Inout_ PWV_STATE State, _In_ ULONG ProtectionDomain, _Out_ PWV_QP *Created)
{
    KIRQL irql;
    PWV_QP qp;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->QpCount >= WV_MAX_QP) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    qp = &State->Qps[State->QpCount++];
    RtlZeroMemory(qp, sizeof(*qp));
    qp->Qpn = WvAllocateQpn(State);
    qp->State = WvQpReset;
    qp->ProtectionDomain = ProtectionDomain;
    qp->InUse = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *Created = qp;
    return STATUS_SUCCESS;
}

/*
 * The QP must pass through RESET, INIT and RTR before it may send. Skipping a step is
 * not allowed by the specification, and the hardware would fault anyway.
 */
static NTSTATUS
WvModifyQp(_Inout_ PWV_QP Qp, _In_ WV_QP_STATE Target)
{
    if (Qp == NULL || Qp->State == WvQpError) {
        return STATUS_INVALID_PARAMETER;
    }

    switch (Target) {
    case WvQpInit:
        if (Qp->State != WvQpReset) {
            return STATUS_INVALID_PARAMETER;
        }
        break;
    case WvQpRtr:
        if (Qp->State != WvQpInit) {
            return STATUS_INVALID_PARAMETER;
        }
        break;
    case WvQpRts:
        if (Qp->State != WvQpRtr) {
            return STATUS_INVALID_PARAMETER;
        }
        break;
    case WvQpError:
        break;                          /* always reachable */
    case WvQpReset:
    default:
        break;
    }

    Qp->State = Target;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Memory registration                                               */
/* ------------------------------------------------------------------ */

/*
 * Registering memory pins it so the device can DMA into it, and mints the two keys.
 * The remote key is the dangerous one: anyone holding it may write that region, which
 * is why it is a per-registration secret rather than a global address.
 */
static NTSTATUS
WvRegisterMemory(_Inout_ PWV_STATE State, _In_ ULONG64 Address, _In_ ULONG64 Length,
                 _Out_ PWV_MR *Registered)
{
    KIRQL irql;
    PWV_MR mr;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->MrCount >= WV_MAX_QP) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mr = &State->MemoryRegions[State->MrCount++];
    RtlZeroMemory(mr, sizeof(*mr));
    mr->VirtualAddress = Address;
    mr->Length = Length;
    mr->Lkey = 0x1000 + State->MrCount;
    mr->Rkey = 0x8000 + State->MrCount;  /* never equal to the local key */
    mr->Registered = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *Registered = mr;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WvDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the verbs IOCTL surface (create/modify QP, register MR, post send/recv). */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
WvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    PWV_QP qp = NULL;
    PWV_MR mr = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wv, sizeof(g_Wv));
    KeInitializeSpinLock(&g_Wv.Lock);
    ExInitializeRundownProtection(&g_Wv.Rundown);
    g_Wv.RandomQpn = 1;
    g_Wv.NextProtectionDomain = 1;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wv.Self = deviceObject;

    if (NT_SUCCESS(WvCreateQp(&g_Wv, 1, &qp))) {
        (VOID)WvModifyQp(qp, WvQpInit);
        (VOID)WvModifyQp(qp, WvQpRtr);
        (VOID)WvModifyQp(qp, WvQpRts);
    }
    (VOID)WvRegisterMemory(&g_Wv, 0x10000000, 0x10000, &mr);

    (VOID)g_Mlx4Parameters;
    (VOID)g_ValueBusyWait;
    (VOID)g_ValueModeFlags;
    (VOID)g_ValueRandomQpn;
    (VOID)g_WinofKey;
    (VOID)g_Sddl;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WvDeviceControl;
    return STATUS_SUCCESS;
}
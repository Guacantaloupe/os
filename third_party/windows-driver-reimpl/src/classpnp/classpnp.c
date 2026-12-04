/*
 * classpnp.c — Clean-room C reimplementation of Microsoft's classpnp.sys
 *               ("SCSI Class System Dll" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "SCSI Class System Dll"; no INF of its own (inbox
 *    component the SCSIAdapter miniport packages depend on). Only TWO DLLs:
 *    ntoskrnl (187) and ksecdd (4).
 * 2. Mechanism:
 *      IoStartPacket / IoStartNextPacket / IoSetStartIoAttributes - the classic
 *          StartIo queue every disk class driver still uses.
 *      IoCsqInitialize / InsertIrp / RemoveNextIrp plus the cancel spin lock -
 *          cancel-safe queueing.
 *      the cache-aware rundown set - the same fast rundown the rest of the
 *          storage stack uses.
 *      ExpInterlockedPushEntrySList / Pop / Flush / QueryDepth - a lock-free
 *          free list of SRBs.
 *      IoReadPartitionTableEx - partitions become child PDOs.
 *      ksecdd: BCryptCreateHash / HashData / FinishHash / DestroyHash - hashing
 *          only. Compare with storport's seventeen BCrypt entry points: classpnp
 *          hashes, storport derives keys.
 *      MCN: the strings MediaChangeNotification, AlwaysDisableMCN,
 *          AlwaysEnableMCN and AutoRunAlwaysDisable show that media-change
 *          detection exists and can be forced off or on by policy.
 *      CopyOffloadMaxTargetDuration - the ODX (offloaded copy) time bound.
 *      IoRecordIoAttribution / IoPropagateIrpExtensionEx - I/O attribution and
 *          IRP extension propagation.
 * 3. Skeleton-level: 272 KB of SRB dispatch is reduced to the trunk.
 *
 * Documented gaps (marked inline):
 *  - The SRB layout and the per-opcode handling branches.
 *  - The error retry policy (count, backoff, hard-error escalation).
 *  - The MCN determination and the media-presence query.
 *  - The ODX token format.
 *  - What the hashing is actually for.
 *  - The partition PDO naming rule.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_MEDIA_CHANGED
#define STATUS_MEDIA_CHANGED ((NTSTATUS)0xC0000023L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI NTSTATUS NTAPI IoRecordIoAttribution(_In_ PVOID Handle, _In_ PVOID Information);
NTKERNELAPI NTSTATUS NTAPI IoPropagateIrpExtensionEx(_In_ PIRP SourceIrp, _In_ PIRP TargetIrp,
                                                      _In_ USHORT Flags);

/* ksecdd hashing (bcrypt.h is absent from this header set). */
typedef PVOID CP_BCRYPT_ALG;
typedef PVOID CP_BCRYPT_HASH;
NTKERNELAPI NTSTATUS NTAPI BCryptOpenAlgorithmProvider(_Out_ CP_BCRYPT_ALG *Algorithm,
                                                       _In_ PCWSTR AlgorithmId,
                                                       _In_opt_ PCWSTR Implementation,
                                                       _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptCreateHash(_In_ CP_BCRYPT_ALG Algorithm,
                                            _Out_ CP_BCRYPT_HASH *Hash,
                                            _In_opt_ PUCHAR Object, _In_ ULONG ObjectLength,
                                            _In_opt_ PUCHAR Secret, _In_ ULONG SecretLength,
                                            _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptHashData(_In_ CP_BCRYPT_HASH Hash, _In_ PUCHAR Input,
                                          _In_ ULONG Length, _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptFinishHash(_In_ CP_BCRYPT_HASH Hash, _Out_ PUCHAR Output,
                                            _In_ ULONG Length, _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptDestroyHash(_In_ CP_BCRYPT_HASH Hash);

#define CP_POOL_TAG 0x6e706c43u   /* 'Clpn' */
#define CP_SRB_FREELIST_DEPTH 64
#define CP_HASH_LENGTH 32

/* Observed strings / policy switches. */
static const WCHAR g_ValueIdleTimeout[] = L"IdleTimeoutInSeconds";
static const WCHAR g_ValueDisableD3Cold[] = L"DisableD3Cold";
static const WCHAR g_ValueIoThreshold[] = L"IoThresholdTime";
static const WCHAR g_ValueMcnDisable[] = L"AlwaysDisableMCN";
static const WCHAR g_ValueMcnEnable[] = L"AlwaysEnableMCN";
static const WCHAR g_ValueAutoRun[] = L"AutoRunAlwaysDisable";
static const WCHAR g_ValueCopyOffload[] = L"CopyOffloadMaxTargetDuration";
static const WCHAR g_ValueIdlePriority[] = L"IdlePrioritySupported";

typedef struct _CP_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    IO_REMOVE_LOCK  RemoveLock;
    IO_CSQ          Csq;
    LIST_ENTRY      PendingRequests;
    SLIST_HEADER    SrbFreeList;        /* ExpInterlocked*EntrySList */
    PVOID           Rundown;            /* cache-aware */
    CP_BCRYPT_ALG   HashAlgorithm;
    ULONG           IdleTimeoutSeconds;
    ULONG           CopyOffloadMaxDuration;
    BOOLEAN         DisableD3Cold;
    BOOLEAN         McnDisabled;        /* AlwaysDisableMCN */
    BOOLEAN         McnEnabled;         /* AlwaysEnableMCN */
    BOOLEAN         AutoRunDisabled;
    BOOLEAN         IdlePrioritySupported;
} CP_DEVICE, *PCP_DEVICE;

static CP_DEVICE g_Cp;

/* ------------------------------------------------------------------ */
/* SRB free list (lock-free)                                         */
/* ------------------------------------------------------------------ */

/*
 * SRBs are recycled through an SLIST, which is why the four
 * ExpInterlocked*EntrySList imports exist.
 * GAP: the SRB layout.
 */
typedef struct _CP_SRB {
    SINGLE_LIST_ENTRY   Link;
    UCHAR               OpCode;
    UCHAR               Status;
    ULONG               DataLength;
} CP_SRB, *PCP_SRB;

static VOID
CpInitializeFreeList(_Inout_ PCP_DEVICE Device)
{
    ULONG i;
    PCP_SRB srb;

    ExInitializeSListHead((PSLIST_HEADER)&Device->SrbFreeList);
    for (i = 0; i < CP_SRB_FREELIST_DEPTH; i++) {
        srb = (PCP_SRB)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*srb), CP_POOL_TAG);
        if (srb == NULL) {
            break;
        }
        RtlZeroMemory(srb, sizeof(*srb));
        (VOID)ExpInterlockedPushEntrySList((PSLIST_HEADER)&Device->SrbFreeList,
                                           (PSLIST_ENTRY)&srb->Link);
    }
}

static PCP_SRB
CpAllocateSrb(_Inout_ PCP_DEVICE Device)
{
    PSLIST_ENTRY entry;

    entry = ExpInterlockedPopEntrySList((PSLIST_HEADER)&Device->SrbFreeList);
    if (entry == NULL) {
        return NULL;
    }
    return CONTAINING_RECORD(entry, CP_SRB, Link);
}

/* ------------------------------------------------------------------ */
/* Media change notification                                         */
/* ------------------------------------------------------------------ */

/*
 * MCN tells the class driver that a disc or a stick was inserted or removed. Two
 * policy values can force it off or on regardless of what the device reports -
 * AutoRunAlwaysDisable rides along with the same decision.
 * GAP: the media-presence query and how the three values interact.
 */
static BOOLEAN
CpMediaChangeEnabled(_In_ PCP_DEVICE Device)
{
    if (Device->McnDisabled) {
        return FALSE;               /* AlwaysDisableMCN */
    }
    if (Device->McnEnabled) {
        return TRUE;                /* AlwaysEnableMCN */
    }
    return TRUE;                    /* device default */
}

static VOID
CpReportMediaChange(_Inout_ PCP_DEVICE Device)
{
    if (!CpMediaChangeEnabled(Device)) {
        return;
    }
    /* GAP: IoReportTargetDeviceChange on the class PDO. */
    UNREFERENCED_PARAMETER(Device);
}

/* ------------------------------------------------------------------ */
/* Hashing                                                           */
/* ------------------------------------------------------------------ */

/*
 * classpnp hashes with ksecdd's BCrypt - hashing only, no key derivation (that
 * is storport's seventeen-function set).
 * GAP: what the digest is used for.
 */
static NTSTATUS
CpHashBuffer(_Inout_ PCP_DEVICE Device, _In_ PVOID Buffer, _In_ ULONG Length,
             _Out_ PUCHAR Digest)
{
    CP_BCRYPT_HASH hash = NULL;
    NTSTATUS status;

    if (Device->HashAlgorithm == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    status = BCryptCreateHash(Device->HashAlgorithm, &hash, NULL, 0, NULL, 0, 0);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = BCryptHashData(hash, (PUCHAR)Buffer, Length, 0);
    if (NT_SUCCESS(status)) {
        status = BCryptFinishHash(hash, Digest, CP_HASH_LENGTH, 0);
    }
    BCryptDestroyHash(hash);
    return status;
}

/* ------------------------------------------------------------------ */
/* Cancel-safe queue                                                 */
/* ------------------------------------------------------------------ */

static VOID CpCsqInsert(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    PCP_DEVICE device = CONTAINING_RECORD(Csq, CP_DEVICE, Csq);

    InsertTailList(&device->PendingRequests, &Irp->Tail.Overlay.ListEntry);
}

static VOID CpCsqRemove(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
}

static PIRP CpCsqPeek(_In_ PIO_CSQ Csq, _In_opt_ PIRP Irp, _In_opt_ PVOID Context)
{
    PCP_DEVICE device = CONTAINING_RECORD(Csq, CP_DEVICE, Csq);
    PLIST_ENTRY entry;

    UNREFERENCED_PARAMETER(Context);

    entry = (Irp == NULL) ? device->PendingRequests.Flink
                         : Irp->Tail.Overlay.ListEntry.Flink;
    if (entry == &device->PendingRequests) {
        return NULL;
    }
    return CONTAINING_RECORD(entry, IRP, Tail.Overlay.ListEntry);
}

static VOID CpCsqAcquire(_In_ PIO_CSQ Csq, _Out_ PKIRQL Irql)
{
    UNREFERENCED_PARAMETER(Csq);
    *Irql = PASSIVE_LEVEL;
}

static VOID CpCsqRelease(_In_ PIO_CSQ Csq, _In_ KIRQL Irql)
{
    UNREFERENCED_PARAMETER(Csq);
    UNREFERENCED_PARAMETER(Irql);
}

static VOID CpCsqCancel(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);

    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* ------------------------------------------------------------------ */
/* StartIo                                                           */
/* ------------------------------------------------------------------ */

/*
 * The class library owns the queue; a miniport only fills in the hardware
 * specific half.
 * GAP: the SRB opcode dispatch.
 */
static VOID
CpStartIo(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PCP_DEVICE device = (PCP_DEVICE)DeviceObject->DeviceExtension;
    PCP_SRB srb;

    srb = CpAllocateSrb(device);
    if (srb != NULL) {
        /* GAP: translate the IRP into an SRB and post it to the miniport. */
        (VOID)ExpInterlockedPushEntrySList((PSLIST_HEADER)&device->SrbFreeList,
                                           (PSLIST_ENTRY)&srb->Link);
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoStartNextPacket(DeviceObject, FALSE);
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PCP_DEVICE device = (PCP_DEVICE)DeviceObject->DeviceExtension;

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Cp, sizeof(g_Cp));
    InitializeListHead(&g_Cp.PendingRequests);
    IoInitializeRemoveLockEx(&g_Cp.RemoveLock, CP_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));
    CpInitializeFreeList(&g_Cp);

    status = IoCreateDevice(DriverObject, sizeof(CP_DEVICE), NULL,
                            FILE_DEVICE_MASS_STORAGE, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cp.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Cp;

    status = IoCsqInitialize(&g_Cp.Csq, CpCsqInsert, CpCsqRemove, CpCsqPeek,
                             CpCsqAcquire, CpCsqRelease, CpCsqCancel);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(deviceObject);
        return status;
    }

    /* Defaults from the parameter strings. */
    g_Cp.IdleTimeoutSeconds = 60;
    g_Cp.CopyOffloadMaxDuration = 4;
    g_Cp.DisableD3Cold = FALSE;
    g_Cp.IdlePrioritySupported = TRUE;

    (VOID)BCryptOpenAlgorithmProvider(&g_Cp.HashAlgorithm, L"SHA256", NULL, 0);

    (VOID)&CpMediaChangeEnabled;
    (VOID)&CpReportMediaChange;
    (VOID)&CpHashBuffer;
    (VOID)g_ValueIdleTimeout;
    (VOID)g_ValueDisableD3Cold;
    (VOID)g_ValueIoThreshold;
    (VOID)g_ValueMcnDisable;
    (VOID)g_ValueMcnEnable;
    (VOID)g_ValueAutoRun;
    (VOID)g_ValueCopyOffload;
    (VOID)g_ValueIdlePriority;
    (VOID)IoReadPartitionTableEx;
    (VOID)IoRecordIoAttribution;
    (VOID)IoPropagateIrpExtensionEx;
    (VOID)PoQueryWatchdogTime;
    (VOID)KeRegisterBugCheckReasonCallback;

    DriverObject->DriverStartIo = CpStartIo;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = CpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_READ] = CpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = CpPassThrough;
    return STATUS_SUCCESS;
}
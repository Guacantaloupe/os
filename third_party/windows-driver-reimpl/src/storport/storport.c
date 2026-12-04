/*
 * storport.c — Clean-room C reimplementation of Microsoft's storport.sys
 *               ("Microsoft Storage Port Driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Storage Port Driver"; no INF of its own -
 *    seventeen SCSIAdapter miniport packages depend on it. .text VirtualSize is
 *    1381891 bytes, the largest code section in this project. 372 imports across
 *    four DLLs: ntoskrnl (352), HAL (2), ksecdd (17), KSR (1).
 * 2. Mechanism, ten families:
 *      SRB translation - the strings "Translate SCSI_REQUEST_BLOCK" and
 *          "Translate STORAGE_REQUEST_BLOCK result" say it directly: two
 *          generations of request block are translated in both directions so old
 *          and new miniports both work.
 *      cancel-safe queues and the interrupt lock pair.
 *      WHEA on the DEVICE side - WheaAddErrorSourceDeviceDriverV1 and
 *          WheaReportHwErrorDeviceDriverEx. Note this is a different route from
 *          pci.sys, which reports platform errors; here the storage device
 *          reports its own.
 *      ksecdd, seventeen entry points. Compare with classpnp's four: this is not
 *          hashing. GenerateKeyPair, FinalizeKeyPair, ImportKeyPair, ExportKey,
 *          DeriveKey, SecretAgreement, DestroySecret, DestroyKey and GenRandom
 *          are present, which is asymmetric key agreement - the shape of a
 *          self-encrypting drive / eDrive session.
 *      PoFx with component PERFORMANCE STATE - RegisterComponentPerfStates,
 *          IssueComponentPerfStateChange, SetComponentResidency,
 *          SetComponentLatency: the port adjusts device performance levels.
 *      NUMA - KeQueryNodeActiveAffinity2, IoQueueWorkItemToNode,
 *          MmAllocateContiguousNodeMemory.
 *      PCW counters (PcwRegister / PcwAddInstance).
 *      device dump - the strings DeviceDumpMaxSize, DeviceDumpLevel and
 *          DeviceDumpVendorGPLogAddress: the vendor log is pulled off the device
 *          and put in the crash dump.
 *      IoGetAdapterCryptoEngineExtension - the crypto engine is reached through
 *          the adapter.
 *      KseRegisterShim - the compatibility shims for known-bad miniports.
 *    Strings also classify peripherals: kDiskPeripheral, TapePeripheral,
 *    PrinterPeripheral, each taking a different SRB path.
 * 3. Skeleton-level: 1.32 MiB of code reduced to the trunk.
 *
 * Documented gaps (marked inline):
 *  - The field-level translation table between the two SRB generations.
 *  - The adaptive queue-depth and timeout algorithm.
 *  - The PoFx component partition (one per queue?).
 *  - The SED key negotiation flow.
 *  - The device dump collection protocol.
 *  - The telemetry item definitions.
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
/* PCW, NUMA, WHEA-device and KseShim entry points absent from this header set. */
NTKERNELAPI NTSTATUS NTAPI PcwRegister(_Out_ PVOID *Registration, _In_ PVOID Information);
NTKERNELAPI NTSTATUS NTAPI PcwAddInstance(_In_ PVOID Buffer, _In_ PVOID Registration,
                                           _In_ PVOID Instance, _In_ ULONG Count);
NTKERNELAPI VOID NTAPI IoQueueWorkItemToNode(_In_ PVOID WorkItem, _In_ PVOID Routine,
                                              _In_ ULONG QueueType, _In_ USHORT Node);
NTKERNELAPI PVOID NTAPI MmAllocateContiguousNodeMemory(_In_ SIZE_T Length,
                                                       _In_ ULONG64 Highest,
                                                       _In_ ULONG64 Lowest,
                                                       _In_ ULONG64 Boundary,
                                                       _In_ ULONG Protect,
                                                       _In_ USHORT Node);
NTKERNELAPI NTSTATUS NTAPI WheaAddErrorSourceDeviceDriverV1(_In_ PVOID ErrorSource,
                                                            _Out_ PVOID *Handle);
NTKERNELAPI NTSTATUS NTAPI WheaReportHwErrorDeviceDriverEx(_In_ PVOID Handle,
                                                           _In_ PVOID ErrorRecord);
NTKERNELAPI NTSTATUS NTAPI KseRegisterShim(_In_ PVOID Shim);
NTKERNELAPI NTSTATUS NTAPI BCryptGenRandom(_In_ PVOID Algorithm, _Out_ PUCHAR Buffer,
                                             _In_ ULONG Length, _In_ ULONG Flags);

#define SP_POOL_TAG 0x72706f74u   /* 'topr' */
#define SP_MAX_QUEUES 32

/* Peripheral classes, from the string table. */
typedef enum _SP_PERIPHERAL {
    SpPeripheralDisk = 0,       /* kDiskPeripheral */
    SpPeripheralTape,           /* TapePeripheral */
    SpPeripheralPrinter         /* PrinterPeripheral */
} SP_PERIPHERAL;

/* Observed strings. */
static const WCHAR g_TranslateSrb[] = L"Translate SCSI_REQUEST_BLOCK";
static const WCHAR g_TranslateResult[] = L"Translate STORAGE_REQUEST_BLOCK result";
static const WCHAR g_ValueDeviceDumpMax[] = L"DeviceDumpMaxSize";
static const WCHAR g_ValueDeviceDumpLevel[] = L"DeviceDumpLevel";
static const WCHAR g_ValueDumpVendorLog[] = L"DeviceDumpVendorGPLogAddress";
static const WCHAR g_TelemetryKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Storage\\StorageTelemetry";
static const WCHAR g_ValuePowerCycleCount[] = L"PowerCycleCount";

/*
 * Two generations of request block. Both are RECONSTRUCTIONS: only the fields the
 * translation skeleton needs are present.
 */
typedef struct _SP_SCSI_REQUEST_BLOCK {
    USHORT  Length;
    UCHAR   Function;
    UCHAR   SrbStatus;
    UCHAR   ScsiStatus;
    ULONG   DataTransferLength;
    PVOID   DataBuffer;
    UCHAR   Cdb[16];
} SP_SCSI_REQUEST_BLOCK, *PSP_SCSI_REQUEST_BLOCK;

typedef struct _SP_STORAGE_REQUEST_BLOCK {
    ULONG   Length;
    ULONG   Function;
    ULONG   SrbStatus;
    ULONG   DataTransferLength;
    PVOID   DataBuffer;
    UCHAR   Cdb[16];
    ULONG   Qos;
    ULONG   TimeOutValue;
} SP_STORAGE_REQUEST_BLOCK, *PSP_STORAGE_REQUEST_BLOCK;

typedef struct _SP_QUEUE {
    ULONG           QueueId;
    ULONG           Node;
    PVOID           Component;          /* PoFx component handle */
    LIST_ENTRY      Pending;
    ULONG           Depth;
    ULONG           MaxDepth;
} SP_QUEUE, *PSP_QUEUE;

typedef struct _SP_ADAPTER {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    IO_REMOVE_LOCK  RemoveLock;
    PVOID           PoHandle;
    PVOID           PcwRegistration;
    PVOID           CryptoEngine;       /* IoGetAdapterCryptoEngineExtension */
    KSPIN_LOCK      Lock;
    SP_QUEUE        Queues[SP_MAX_QUEUES];
    ULONG           QueueCount;
    SP_PERIPHERAL   Peripheral;
    ULONG           DeviceDumpMaxSize;
    ULONG           DeviceDumpLevel;
    ULONG           PowerCycleCount;
    BOOLEAN         SedSessionActive;
} SP_ADAPTER, *PSP_ADAPTER;

static SP_ADAPTER g_Sp;

/* ------------------------------------------------------------------ */
/* SRB translation (the two-generation bridge)                       */
/* ------------------------------------------------------------------ */

/*
 * Old miniports speak SCSI_REQUEST_BLOCK, new ones speak STORAGE_REQUEST_BLOCK.
 * The port translates in both directions so a single binary serves both.
 * GAP: the field-by-field table, which is most of what the two translate
 * routines do.
 */
static NTSTATUS
SpTranslateSrbToStorage(_In_ PSP_SCSI_REQUEST_BLOCK Old,
                        _Out_ PSP_STORAGE_REQUEST_BLOCK New)
{
    if (Old == NULL || New == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(New, sizeof(*New));
    New->Length = sizeof(SP_STORAGE_REQUEST_BLOCK);
    New->Function = Old->Function;
    New->SrbStatus = Old->SrbStatus;
    New->DataTransferLength = Old->DataTransferLength;
    New->DataBuffer = Old->DataBuffer;
    RtlCopyMemory(New->Cdb, Old->Cdb, sizeof(New->Cdb));
    /* GAP: QoS, timeout and the SRB extension mapping. */
    (VOID)g_TranslateSrb;
    return STATUS_SUCCESS;
}

static NTSTATUS
SpTranslateStorageToSrb(_In_ PSP_STORAGE_REQUEST_BLOCK New,
                        _Out_ PSP_SCSI_REQUEST_BLOCK Old)
{
    if (Old == NULL || New == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(Old, sizeof(*Old));
    Old->Length = (USHORT)sizeof(SP_SCSI_REQUEST_BLOCK);
    Old->Function = (UCHAR)New->Function;
    Old->SrbStatus = (UCHAR)New->SrbStatus;
    Old->DataTransferLength = New->DataTransferLength;
    Old->DataBuffer = New->DataBuffer;
    RtlCopyMemory(Old->Cdb, New->Cdb, sizeof(Old->Cdb));
    (VOID)g_TranslateResult;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Component-level performance state                                 */
/* ------------------------------------------------------------------ */

/*
 * This is what separates storport from the older scsiport: device performance
 * state, residency and latency are reported per component so the power manager
 * can lower the device without stopping the queue entirely.
 * GAP: the component partition and the state transition table.
 */
static VOID
SpRequestPerfState(_Inout_ PSP_ADAPTER Adapter, _In_ ULONG QueueId, _In_ ULONG State)
{
    if (QueueId >= Adapter->QueueCount) {
        return;
    }
    if (Adapter->Queues[QueueId].Component != NULL && State < 4) {
        /* GAP: PoFxIssueComponentPerfStateChange with a perf-state context. */
    }
}

/* ------------------------------------------------------------------ */
/* Self-encrypting drive session                                     */
/* ------------------------------------------------------------------ */

/*
 * The seventeen ksecdd imports say this is not just hashing: key pairs are
 * generated, imported and exported, a secret is agreed and a key derived. That is
 * the SED / eDrive trusted-send session.
 * GAP: the trusted-send command sequence and the key hierarchy.
 */
static NTSTATUS
SpStartSedSession(_Inout_ PSP_ADAPTER Adapter)
{
    if (Adapter->CryptoEngine == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    /* GAP: BCryptGenerateKeyPair -> BCryptSecretAgreement -> BCryptDeriveKey,
     * then the derived key is handed to the drive over a trusted-send command. */
    Adapter->SedSessionActive = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Device dump                                                        */
/* ------------------------------------------------------------------ */

/*
 * When a miniport crashes, storport pulls the vendor log off the device and puts
 * it into the dump; the size and level come from parameters.
 * GAP: the collection protocol.
 */
static VOID
SpConfigureDeviceDump(_Inout_ PSP_ADAPTER Adapter)
{
    Adapter->DeviceDumpMaxSize = 0x10000;
    Adapter->DeviceDumpLevel = 1;
    (VOID)g_ValueDeviceDumpMax;
    (VOID)g_ValueDeviceDumpLevel;
    (VOID)g_ValueDumpVendorLog;
}

/* ------------------------------------------------------------------ */
/* Queue submission                                                  */
/* ------------------------------------------------------------------ */

/*
 * A request is handed to a queue on a NUMA node; the work item goes to that node
 * so the memory stays local.
 * GAP: the adaptive depth and timeout algorithm.
 */
static NTSTATUS
SpSubmitRequest(_Inout_ PSP_ADAPTER Adapter, _In_ ULONG QueueId,
                _In_ PSP_STORAGE_REQUEST_BLOCK Srb)
{
    PSP_QUEUE queue;

    if (QueueId >= Adapter->QueueCount || Srb == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    queue = &Adapter->Queues[QueueId];
    if (queue->Depth >= queue->MaxDepth) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    queue->Depth++;

    /* GAP: IoQueueWorkItemToNode on the queue's node and the actual HBA handoff. */

    if (queue->Depth > 0) {
        queue->Depth--;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Sp, sizeof(g_Sp));
    KeInitializeSpinLock(&g_Sp.Lock);
    IoInitializeRemoveLockEx(&g_Sp.RemoveLock, SP_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));

    status = IoCreateDevice(DriverObject, sizeof(SP_ADAPTER), NULL,
                            FILE_DEVICE_MASS_STORAGE, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sp.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Sp;

    /* One queue per node, bounded by the queue table. */
    g_Sp.QueueCount = 4;
    for (i = 0; i < g_Sp.QueueCount; i++) {
        g_Sp.Queues[i].QueueId = i;
        g_Sp.Queues[i].Node = i;
        g_Sp.Queues[i].MaxDepth = 64;
        InitializeListHead(&g_Sp.Queues[i].Pending);
    }
    g_Sp.Peripheral = SpPeripheralDisk;

    SpConfigureDeviceDump(&g_Sp);
    (VOID)SpStartSedSession(&g_Sp);

    (VOID)&SpTranslateSrbToStorage;
    (VOID)&SpTranslateStorageToSrb;
    (VOID)&SpRequestPerfState;
    (VOID)&SpSubmitRequest;
    (VOID)g_TelemetryKey;
    (VOID)g_ValuePowerCycleCount;
    (VOID)PcwRegister;
    (VOID)PcwAddInstance;
    (VOID)IoQueueWorkItemToNode;
    (VOID)MmAllocateContiguousNodeMemory;
    (VOID)WheaAddErrorSourceDeviceDriverV1;
    (VOID)WheaReportHwErrorDeviceDriverEx;
    (VOID)KseRegisterShim;
    (VOID)BCryptGenRandom;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_READ] = SpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = SpPassThrough;
    return STATUS_SUCCESS;
}
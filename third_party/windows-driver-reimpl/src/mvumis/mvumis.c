/*
 * mvumis.c — Clean-room C reimplementation of Marvell's mvumis.sys
 *            ("Marvell Flash Controller Driver" 1.0.5.1016; the image still
 *             carries its original name speedyst.sys)
 *
 * Methodology: import table + string table driven. No vendor source or
 * decompiler output used. Evidence: ../../analysis/mvumis_analysis.md
 *
 * What the driver is: a **StorPort miniport** for a Marvell flash controller -
 * the same family as the project's stexstor / sisraid2 / sisraid4 / percsas2i
 * drivers. Its ntoskrnl imports add three behaviours on top of that template:
 *
 *   RtlCreateRegistryKey + RtlWriteRegistryValue  - publish adapter information
 *                                                   into the registry (a habit
 *                                                   inherited from speedyst.sys)
 *   KeInitializeDpc + KeInsertQueueDpc            - deferred SRB completion
 *   IoAllocateErrorLogEntry + IoWriteErrorLogEntry - error logging
 *   DbgPrintEx + vsprintf_s                       - formatted diagnostics
 *
 * Documented gaps (marked inline):
 *  - The HW_INITIALIZATION_DATA callback set and the SRB dispatch branches
 *    (the image is ~19 KiB of code; only the skeleton is reproduced here).
 *  - The registry key path/value written by RtlCreateRegistryKey.
 *  - The vendor/device ID table consulted by HwFindAdapter.
 *  - What triggers the deferred (DPC) completion.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif

#define MV_POOL_TAG 0x7375564du   /* 'MVus' */

/* ------------------------------------------------------------------ */
/* StorPort interface (declared locally; no storport.h in the headers)  */
/* ------------------------------------------------------------------ */

typedef struct _MV_ADAPTER_EXTENSION MV_ADAPTER, *PMV_ADAPTER;

/* Minimal HW_INITIALIZATION_DATA: the fields the reimplementation needs.
 * GAP: the real structure carries many more callbacks (see the family
 * implementations stexstor.c / sisraid2.c for the same pattern). */
typedef struct _MV_HW_INIT_DATA {
    ULONG HwInitializationDataSize;
    ULONG AdapterInterfaceType;
    ULONG HwInit1;                 /* vendor/spec path */
    ULONG HwInit2;
    NTSTATUS (NTAPI *HwInitialize)(_In_ PMV_ADAPTER Adapter);
    BOOLEAN  (NTAPI *HwStartIo)(_In_ PMV_ADAPTER Adapter, _In_ PVOID Srb);
    NTSTATUS (NTAPI *HwFindAdapter)(_In_ PMV_ADAPTER Adapter, _In_ PVOID Context,
                                    _In_ PVOID BusInformation, _In_ PVOID ArgumentString,
                                    _Out_ PULONG Again);
    BOOLEAN  (NTAPI *HwResetBus)(_In_ PMV_ADAPTER Adapter, _In_ ULONG PathId);
    ULONG    AdapterState;
    ULONG    Reserved[8];
} MV_HW_INIT_DATA, *PMV_HW_INIT_DATA;

NTKERNELAPI NTSTATUS NTAPI StorPortInitialize(_In_ PDRIVER_OBJECT DriverObject,
                                              _In_ PUNICODE_STRING RegistryPath,
                                              _In_ PMV_HW_INIT_DATA HwInitializationData);

NTKERNELAPI VOID NTAPI StorPortNotification(_In_ ULONG NotificationType,
                                            _In_ PMV_ADAPTER Adapter,
                                            _In_ PVOID Argument, ...);

/* ------------------------------------------------------------------ */
/* Adapter                                                             */
/* ------------------------------------------------------------------ */

struct _MV_ADAPTER_EXTENSION {
    PVOID           Registers;          /* mapped controller window */
    ULONG           RegisterLength;
    KDPC            CompletionDpc;      /* KeInitializeDpc / KeInsertQueueDpc */
    PDEVICE_OBJECT  DeviceObject;       /* for IoAllocateErrorLogEntry */
    ULONG           PathId;
    BOOLEAN         InterruptConnected;
};

/* Deferred completion (KeInsertQueueDpc at the end of an SRB). */
static VOID
MvCompletionDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1,
                _In_opt_ PVOID Arg2)
{
    PMV_ADAPTER adapter = (PMV_ADAPTER)Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (adapter == NULL) {
        return;
    }
    /* GAP: the SRB completion itself (StorPortNotification RequestComplete). */
    StorPortNotification(0 /* RequestComplete */, adapter, NULL);
}

/* Adapter information written into the registry (RtlCreateRegistryKey +
 * RtlWriteRegistryValue).
 * GAP: the key path and the value set are not recovered. */
static VOID
MvPublishAdapterInfo(_In_ PMV_ADAPTER Adapter)
{
    UNICODE_STRING keyPath;

    RtlInitUnicodeString(&keyPath, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\mvumis\\Parameters");
    (VOID)RtlCreateRegistryKey(RTL_REGISTRY_ABSOLUTE, keyPath.Buffer);
    (VOID)RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, keyPath.Buffer,
                                L"PathId", REG_DWORD, &Adapter->PathId,
                                sizeof(Adapter->PathId));
}

/* ------------------------------------------------------------------ */
/* Miniport callbacks                                                  */
/* ------------------------------------------------------------------ */

/* HwFindAdapter: match the controller.
 * GAP: the vendor/device ID table is not recovered. */
static NTSTATUS NTAPI
MvFindAdapter(_In_ PMV_ADAPTER Adapter, _In_ PVOID Context, _In_ PVOID BusInformation,
              _In_ PVOID ArgumentString, _Out_ PULONG Again)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ArgumentString);

    *Again = 0;
    Adapter->PathId = 0;
    return STATUS_SUCCESS;
}

/* HwInitialize: program the controller and arm the completion DPC. */
static NTSTATUS NTAPI
MvHwInitialize(_In_ PMV_ADAPTER Adapter)
{
    /* GAP: register programming. The completion DPC is armed here because the
     * SRB path defers its completions through it. */
    KeInitializeDpc(&Adapter->CompletionDpc, MvCompletionDpc, Adapter);
    return STATUS_SUCCESS;
}

/* HwStartIo: SRB dispatch.
 * GAP: the per-opcode branches (read/write/flush/SCSI passthrough). */
static BOOLEAN NTAPI
MvHwStartIo(_In_ PMV_ADAPTER Adapter, _In_ PVOID Srb)
{
    UNREFERENCED_PARAMETER(Srb);

    /* Defer the completion through the DPC, as the imports suggest. */
    KeInsertQueueDpc(&Adapter->CompletionDpc, NULL, NULL);
    return TRUE;
}

/* HwResetBus. */
static BOOLEAN NTAPI
MvHwResetBus(_In_ PMV_ADAPTER Adapter, _In_ ULONG PathId)
{
    UNREFERENCED_PARAMETER(PathId);
    (VOID)Adapter;
    return TRUE;
}

/* Error log entry (IoAllocateErrorLogEntry / IoWriteErrorLogEntry). */
static VOID
MvLogError(_In_ PMV_ADAPTER Adapter, _In_ ULONG ErrorCode)
{
    PIO_ERROR_LOG_PACKET packet;

    if (Adapter->DeviceObject == NULL) {
        return;
    }
    packet = (PIO_ERROR_LOG_PACKET)IoAllocateErrorLogEntry(Adapter->DeviceObject,
                                                           sizeof(IO_ERROR_LOG_PACKET));
    if (packet == NULL) {
        return;
    }
    packet->ErrorCode = ErrorCode;
    packet->UniqueErrorValue = Adapter->PathId;
    packet->DumpDataSize = 0;
    IoWriteErrorLogEntry(packet);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    static MV_HW_INIT_DATA hwInitData;

    RtlZeroMemory(&hwInitData, sizeof(hwInitData));
    hwInitData.HwInitializationDataSize = sizeof(MV_HW_INIT_DATA);
    hwInitData.AdapterInterfaceType = 4;            /* PCIBus */
    hwInitData.HwInitialize = MvHwInitialize;
    hwInitData.HwStartIo = MvHwStartIo;
    hwInitData.HwFindAdapter = MvFindAdapter;
    hwInitData.HwResetBus = MvHwResetBus;

    /* Keep the diagnostic paths reachable (they are the driver's only
     * non-StorPort side effects). */
    (VOID)&MvPublishAdapterInfo;
    (VOID)&MvLogError;

    return StorPortInitialize(DriverObject, RegistryPath, &hwInitData);
}
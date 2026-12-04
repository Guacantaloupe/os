/*
 * hpsamd.c — Clean-room C reimplementation of HP's HpSAMD.sys
 *            (HP Smart Array StorPort miniport)
 *
 * Methodology: import table driven. No vendor source or decompiler output used.
 * Evidence: ../../analysis/hpsamd_analysis.md
 *
 * What the driver is: a StorPort miniport - the project's eighth member of that
 * family (stexstor, sisraid2, sisraid4, percsas2i, pciide, intelide, mvumis).
 * Its import set is the complete StorPort IO toolkit, which tells us what it
 * does beyond the template:
 *
 *     StorPortInitialize                - register HW_INITIALIZATION_DATA
 *     StorPortNotification              - request completion / next request
 *     StorPortGetScatterGatherList      - DMA scatter/gather for each SRB
 *     StorPortBusy + StorPortReady      - queue depth gating
 *     StorPortSynchronizeAccess         - serialize against ISR/DPC (reset path)
 *     StorPortExtendedFunction          - extended services (queue depth etc.)
 *     StorPortStallExecution            - short busy waits
 *     StorPortGetBusData / FreeDeviceBase - PCI config access
 *     StorPortDebugPrint                - diagnostics
 *
 * With 43 KiB of code this is a full SRB dispatcher; the skeleton below keeps
 * the recovered call structure and marks the command tables as gaps.
 *
 * Documented gaps (marked inline):
 *  - The complete HW_INITIALIZATION_DATA callback set (HwAdapterControl,
 *    HwDeviceControl, HwBuildIo, ...).
 *  - The SCSI opcode to hardware command table.
 *  - The scatter/gather descriptor format and DMA setup.
 *  - The reset / error-recovery state machine.
 *  - The device queue depth policy applied through StorPortExtendedFunction.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

#define HP_POOL_TAG 0x53617048u   /* 'HpaS' */

/* StorPort interface, declared locally (no storport.h in the shipped headers). */
typedef struct _HP_ADAPTER HP_ADAPTER, *PHP_ADAPTER;

typedef struct _HP_HW_INIT_DATA {
    ULONG    HwInitializationDataSize;
    ULONG    AdapterInterfaceType;
    ULONG    HwInitReserved[2];
    NTSTATUS (NTAPI *HwInitialize)(_In_ PHP_ADAPTER Adapter);
    BOOLEAN  (NTAPI *HwStartIo)(_In_ PHP_ADAPTER Adapter, _In_ PVOID Srb);
    NTSTATUS (NTAPI *HwFindAdapter)(_In_ PHP_ADAPTER Adapter, _In_ PVOID Context,
                                   _In_ PVOID BusInformation, _In_ PVOID ArgumentString,
                                   _Out_ PULONG Again);
    BOOLEAN  (NTAPI *HwResetBus)(_In_ PHP_ADAPTER Adapter, _In_ ULONG PathId);
    ULONG    AdapterState;
    ULONG    Reserved[8];
} HP_HW_INIT_DATA, *PHP_HW_INIT_DATA;

NTKERNELAPI NTSTATUS NTAPI StorPortInitialize(_In_ PDRIVER_OBJECT DriverObject,
                                             _In_ PUNICODE_STRING RegistryPath,
                                             _In_ PHP_HW_INIT_DATA HwInitializationData);
NTKERNELAPI VOID NTAPI StorPortNotification(_In_ ULONG NotificationType,
                                            _In_ PHP_ADAPTER Adapter,
                                            _In_ PVOID Argument, ...);
NTKERNELAPI VOID NTAPI StorPortBusy(_In_ PHP_ADAPTER Adapter, _In_ ULONG RequestsToComplete);
NTKERNELAPI VOID NTAPI StorPortReady(_In_ PHP_ADAPTER Adapter);
NTKERNELAPI BOOLEAN NTAPI StorPortSynchronizeAccess(_In_ PHP_ADAPTER Adapter,
                                                    _In_ PVOID SynchronizeRoutine,
                                                    _In_ PVOID Context);
NTKERNELAPI BOOLEAN NTAPI StorPortGetScatterGatherList(_In_ PHP_ADAPTER Adapter,
                                                       _In_ PVOID Srb,
                                                       _Out_ PVOID *ScatterGatherList,
                                                       _In_ BOOLEAN WriteToDevice);

struct _HP_ADAPTER {
    PVOID           Registers;              /* mapped controller window */
    ULONG           RegisterLength;
    PDEVICE_OBJECT  DeviceObject;
    ULONG           PathId;
    ULONG           QueueDepth;
    BOOLEAN         Busy;
};

/* Reset routine run under StorPortSynchronizeAccess: it must not race the ISR. */
static BOOLEAN
HpResetAdapter(_In_ PHP_ADAPTER Adapter)
{
    /* GAP: controller reset sequence. */
    (VOID)Adapter;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Miniport callbacks                                                  */
/* ------------------------------------------------------------------ */

/* HwFindAdapter: PCI configuration match through StorPortGetBusData.
 * GAP: the vendor/device ID table. */
static NTSTATUS NTAPI
HpFindAdapter(_In_ PHP_ADAPTER Adapter, _In_ PVOID Context, _In_ PVOID BusInformation,
              _In_ PVOID ArgumentString, _Out_ PULONG Again)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ArgumentString);

    *Again = 0;
    Adapter->PathId = 0;
    Adapter->QueueDepth = 32;       /* GAP: from StorPortExtendedFunction policy */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
HpHwInitialize(_In_ PHP_ADAPTER Adapter)
{
    /* GAP: register programming and initial busy gate. */
    StorPortBusy(Adapter, 1);
    Adapter->Busy = TRUE;
    StorPortReady(Adapter);
    Adapter->Busy = FALSE;
    return STATUS_SUCCESS;
}

/* HwStartIo: gate the queue, fetch the SG list, hand the SRB to the hardware.
 * GAP: the SCSI opcode dispatch table and the hardware command encoding. */
static BOOLEAN NTAPI
HpStartIo(_In_ PHP_ADAPTER Adapter, _In_ PVOID Srb)
{
    PVOID sgList = NULL;
    BOOLEAN write = FALSE;

    if (Adapter->Busy) {
        return FALSE;               /* StorPort will retry */
    }
    Adapter->Busy = TRUE;

    (VOID)StorPortGetScatterGatherList(Adapter, Srb, &sgList, write);
    (VOID)sgList;

    /* Completion goes through StorPortNotification; the real driver defers it
     * from its ISR/DPC. */
    StorPortNotification(0 /* RequestComplete */, Adapter, Srb);
    Adapter->Busy = FALSE;
    return TRUE;
}

/* HwResetBus: serialize the reset against the interrupt path. */
static BOOLEAN NTAPI
HpResetBus(_In_ PHP_ADAPTER Adapter, _In_ ULONG PathId)
{
    UNREFERENCED_PARAMETER(PathId);

    return StorPortSynchronizeAccess(Adapter, (PVOID)&HpResetAdapter, Adapter);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    static HP_HW_INIT_DATA hwInitData;

    RtlZeroMemory(&hwInitData, sizeof(hwInitData));
    hwInitData.HwInitializationDataSize = sizeof(HP_HW_INIT_DATA);
    hwInitData.AdapterInterfaceType = 4;            /* PCIBus */
    hwInitData.HwInitialize = HpHwInitialize;
    hwInitData.HwStartIo = HpStartIo;
    hwInitData.HwFindAdapter = HpFindAdapter;
    hwInitData.HwResetBus = HpResetBus;

    return StorPortInitialize(DriverObject, RegistryPath, &hwInitData);
}
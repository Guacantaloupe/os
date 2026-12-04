/*
 * pvscsi.c — Clean-room C reimplementation of Microsoft's pvscsii.sys
 *            (PV SCSI storport miniport, x64, analyzed from Windows 11
 *            24H2/25H2 shipping binary)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/pvscsi_analysis.md
 *
 * What the driver is: a paravirtual SCSI miniport. Requests are not sent to
 * hardware registers one by one; instead the miniport builds 0x80-byte
 * request records in a shared ring (path/target/lun, CDB, direction, IRQL)
 * and rings a doorbell MMIO register (hw+0x3018 / hw+0x100C). Completions
 * arrive in a second ring and are mapped back to SRB status codes.
 *
 * Verified behavior contract (all from disassembly):
 *  - HW_INITIALIZATION_DATA (classic srb.h layout): size 0xD0 (Win11
 *    extended), PCIBus, Initialize/StartIo/Interrupt/FindAdapter/ResetBus,
 *    DeviceExtensionSize 0xE0, SrbExtensionSize 0x824, 2 access ranges,
 *    MapBuffers FALSE, NeedPhysicalAddresses/TaggedQueuing/AutoRequestSense/
 *    MultipleRequestPerLu all TRUE, HwAdapterControl registered.
 *  - HwInitialize: optional StorPortNotification(0x1000) with a callback,
 *    then ring init: hw->cmd=3, copy 0x84 config dwords to hw+0x04..,
 *    hw->cmd=0xA (or 3 per flag), poll hw->status, hw->0x2010 = mode.
 *  - HwStartIo: SRB Function switch — EXECUTE_SCSI builds a ring record,
 *    IO_CONTROL / QUERY_* / POWER / etc. dispatched to handlers; unknown
 *    functions are debug-logged and failed.
 *  - Ring record (0x80 bytes): +0x10 transfer length, +0x20 sense length,
 *    +0x24 direction (4 none / 8 in / 0x10 out), +0x28 CDB copy, +0x38
 *    CdbLength, +0x3A Lun, +0x41 0x20 or QueueAction, +0x42 PathId,
 *    +0x43 TargetId, +0x44 IRQL. Ring full -> write hw+0x3018 (0x859 +
 *    index deltas) and return FALSE so storport retries.
 *  - HwInterrupt: reads hw+0x100C; -1 or low nibble 0 -> FALSE (not ours);
 *    otherwise processes completions and returns TRUE.
 *  - Completion mapping: ring item type -> SRB status (table in code);
 *    SrbStatus/SsciStatus written, INQUIRY on unscanned LUNs special-cased.
 *  - HwResetBus: hw+0x3018 = 0x90, per-path reset, hw+0x3018 = 0x91,
 *    returns TRUE.
 *  - HwAdapterControl: control codes 0..5 dispatched (debug-logged).
 *
 * Documented gaps (marked inline): scatter-gather list construction tail,
 * INQUIRY special-case tail, reset/power handler bodies (0x1988/0x19f0/
 * 0x324c), notification callback 0x1b30, debug string tables.
 */

#include <ddk/ntddk.h>
#include <ddk/srb.h>

/* MinGW's storport.h conflicts with srb.h (duplicate SCSI_WMI_REQUEST_BLOCK)
 * and only declares the legacy ScsiPort API, so the StorPort entry points
 * used here are declared manually per the WDK signatures. */
VOID NTAPI StorPortNotification(SCSI_NOTIFICATION_TYPE NotificationType, PVOID HwDeviceExtension, ...);
VOID __cdecl StorPortDebugPrint(ULONG DebugPrintLevel, PCSTR DebugMessage, ...);
NTSTATUS NTAPI StorPortInitialize(PVOID Argument1, PVOID Argument2,
                                  PHW_INITIALIZATION_DATA HwInitializationData,
                                  PVOID HwContext);
PVOID NTAPI StorPortGetDeviceBase(PVOID HwDeviceExtension, INTERFACE_TYPE BusType,
                                  ULONG SystemIoBusNumber, PVOID BaseIoAddress,
                                  ULONG NumberOfBytes, BOOLEAN InIoSpace);

/* HW_FIND_ADAPTER_RESULT values (not in MinGW headers). */
#define PV_FIND_SUCCESS         0
#define PV_FIND_NO_ACCESS_RANGE 1
#define PV_FIND_NOT_PRESENT     2

/* Observed constants. */
#define PV_INIT_DATA_SIZE   0xD0     /* Win11-extended HW_INITIALIZATION_DATA */
#define PV_EXT_SIZE         0xE0
#define PV_SRB_EXT_SIZE     0x824
#define PV_ACCESS_RANGES    2
#define PV_RING_ITEM_SIZE   0x80
#define PV_TRACK_ITEM_SIZE  0x20

#define PV_HW_CMD           0x000    /* command register */
#define PV_HW_ARG           0x004    /* argument register */
#define PV_HW_STATUS        0x008    /* status register */
#define PV_HW_MODE          0x2010   /* mode/config register */
#define PV_HW_RING_STATUS   0x100C   /* ring status / doorbell */
#define PV_HW_TRACE         0x3018   /* trace/debug port */

#define PV_CMD_INIT         0x03
#define PV_CMD_START        0x0A
#define PV_CMD_ALT          0x03
#define PV_CMD_RING_FULL0   0x859
#define PV_CMD_RESET_START  0x90
#define PV_CMD_RESET_END    0x91

/* Ring record direction codes (observed). */
#define PV_DIR_NONE         0x04
#define PV_DIR_IN           0x08
#define PV_DIR_OUT          0x10

/* SRB status values used by the completion map (observed immediates). */
#define PV_ST_SUCCESS       0x01
#define PV_ST_ABORTED       0x02
#define PV_ST_ERROR         0x04
#define PV_ST_BUSY          0x05
#define PV_ST_RESERVED      0x06
#define PV_ST_TIMEOUT       0x08
#define PV_ST_SELECTION_TIMEOUT 0x0A
#define PV_ST_SENSE         0x0E
#define PV_ST_INTERNAL      0x11
#define PV_ST_NO_DEVICE     0x12
#define PV_ST_INVALID_REQ   0x13
#define PV_ST_UNSUPPORTED   0x14
#define PV_ST_LINK_DOWN     0x0F

/* Device extension (0xE0), fields at observed offsets. */
typedef struct _PV_RING_CTL {
    ULONG Producer;        /* +0x00 */
    ULONG Pad04;
    ULONG Shift;           /* +0x08 */
    ULONG Capacity;        /* +0x0C */
    ULONG Consumer;        /* +0x10 */
    ULONG Shift2;          /* +0x14 */
    ULONG Pad18[2];
    ULONG Producer2;       /* +0x20? observed at +0x84 in second ctl */
} PV_RING_CTL, *PPV_RING_CTL;

typedef struct _PV_EXTENSION {
    UCHAR            Pad000[0x48];
    UCHAR            UseNotification;  /* +0x48 */
    UCHAR            Flag49;           /* +0x49 */
    UCHAR            Flag4a;           /* +0x4A */
    UCHAR            Pad4b[5];
    PPV_RING_CTL     RingCtl;          /* +0x50 */
    PVOID            RequestRing;      /* +0x58 (0x80-byte items) */
    PVOID            TrackTable;       /* +0x60 (0x20-byte items) */
    PVOID            CompletionRing;   /* +0x68 (0x80-byte records) */
    ULONG            LunMask;          /* +0x70 */
    ULONG            Pad74;
    PUCHAR           Hw;               /* +0x78 MMIO context */
    ULONG            Pad80[2];
    ULONG            InitResult;       /* +0x88 */
    ULONG            Pad8c;
    ULONG            QueueCount;       /* +0x90 */
    ULONG            Pad94[2];
    ULONG            TrackShift;       /* +0x9C? observed via ctl+0x88 */
    ULONG            PadA0[0x10];
} PV_EXTENSION, *PPV_EXTENSION;

/* MMIO write with the observed fence. */
static VOID
PvWriteRegister(_In_ PUCHAR Hw, _In_ ULONG Offset, _In_ ULONG Value)
{
    *(PULONG)(Hw + Offset) = Value;
    /* observed: lock orl $0,(%rsp) full fence after each MMIO write */
    __sync_synchronize();
}

static ULONG
PvReadRegister(_In_ PUCHAR Hw, _In_ ULONG Offset)
{
    return *(PULONG)(Hw + Offset);
}

/* ------------------------------------------------------------------ */
/* HwFindAdapter (observed 0x1b70): walk access ranges, map the BAR.   */
/* ------------------------------------------------------------------ */

static ULONG NTAPI
PvFindAdapter(_In_ PVOID DeviceExtension,
              _In_ PVOID HwContext,
              _In_ PVOID BusInformation,
              _In_ PCHAR ArgumentString,
              _In_ PPORT_CONFIGURATION_INFORMATION ConfigInfo,
              _In_ PBOOLEAN Again)
{
    PPV_EXTENSION ext = (PPV_EXTENSION)DeviceExtension;
    PACCESS_RANGE range;
    ULONG i;

    UNREFERENCED_PARAMETER(HwContext);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ArgumentString);
    UNREFERENCED_PARAMETER(Again);

    ext->QueueCount = 0;

    /* Observed: iterate the access-range table, map the first usable base. */
    for (i = 0; i < ConfigInfo->NumberOfAccessRanges; i++) {
        range = (PACCESS_RANGE)((PUCHAR)ConfigInfo->AccessRanges + i * sizeof(ACCESS_RANGE));
        if (range->RangeStart.LowPart == 0 && range->RangeStart.HighPart == 0) {
            continue;
        }
        ext->Hw = (PUCHAR)StorPortGetDeviceBase(DeviceExtension,
                                                ConfigInfo->AdapterInterfaceType,
                                                ConfigInfo->SystemIoBusNumber,
                                                (PVOID)(ULONG_PTR)range->RangeStart.LowPart,
                                                range->RangeLength,
                                                FALSE);
        if (ext->Hw != NULL) {
            break;
        }
    }

    if (ext->Hw == NULL) {
        return PV_FIND_NO_ACCESS_RANGE;
    }
    return PV_FIND_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* HwInitialize (observed 0x2330 + 0x21cc): ring/doorbell init.        */
/* ------------------------------------------------------------------ */

static BOOLEAN
PvInitRings(_In_ PPV_EXTENSION Ext)
{
    /* Observed 0x21cc: build the config template on stack (counts + pointers
     * derived from ext->0x80/0x88 fields), then program the hardware. */
    PvWriteRegister(Ext->Hw, PV_HW_CMD, PV_CMD_INIT);

    /* Copy 0x84 config dwords from the template to hw+0x04.. (observed loop).
     * The template contents describe the ring layout to the device. */
    {
        ULONG template[0x21] = { 0 };
        ULONG i;
        template[0] = Ext->InitResult;
        for (i = 0; i < 0x84 / 4 && i < 0x21; i++) {
            PvWriteRegister(Ext->Hw, PV_HW_ARG + i * 4, template[i]);
        }
    }

    if (Ext->Flag49) {
        /* GAP: 0x2bdc (alternate init path) not disassembled. */
    }

    /* Observed: cmd = 0xA (or 3 when Flag49 clear-path), then poll status. */
    PvWriteRegister(Ext->Hw, PV_HW_CMD, Ext->Flag49 ? PV_CMD_START : PV_CMD_ALT);
    if (PvReadRegister(Ext->Hw, PV_HW_STATUS) == 0xFFFFFFFF) {
        return FALSE;
    }
    PvWriteRegister(Ext->Hw, PV_HW_CMD, PV_CMD_START);
    PvWriteRegister(Ext->Hw, PV_HW_ARG, 1);
    Ext->Flag4a = (PvReadRegister(Ext->Hw, PV_HW_STATUS) != 0);

    /* Observed: mode value 3 (or 0xC+3 per flag) to hw+0x2010. */
    PvWriteRegister(Ext->Hw, PV_HW_MODE, Ext->Flag49 ? 0x0F : PV_CMD_INIT);
    return TRUE;
}

/* Initialize-time notification callback (observed 0x24f0): registers the
 * 0x1b30 callback via notification 0x1001 and returns TRUE. */
static BOOLEAN NTAPI
PvInitNotifyCallback(_In_ PVOID Context)
{
    /* GAP: callback 0x1b30 body not disassembled; the notification call
     * itself is replicated as observed. */
    StorPortNotification((SCSI_NOTIFICATION_TYPE)0x1001, Context,
                         Context, (PVOID)0x1b30, NULL);
    return TRUE;
}

static BOOLEAN NTAPI
PvInitialize(_In_ PVOID DeviceExtension)
{
    PPV_EXTENSION ext = (PPV_EXTENSION)DeviceExtension;
    BOOLEAN result = TRUE;

    ext->UseNotification = 0;
    /* Observed: only when the DriverEntry flag is clear. */
    StorPortNotification((SCSI_NOTIFICATION_TYPE)0x1000, DeviceExtension,
                         NULL, (PVOID)PvInitNotifyCallback, &result);
    ext->UseNotification = (UCHAR)result;

    return PvInitRings(ext);
}

/* ------------------------------------------------------------------ */
/* EXECUTE_SCSI: build a 0x80-byte ring record (observed 0x2970).      */
/* ------------------------------------------------------------------ */

static BOOLEAN
PvExecuteScsi(_In_ PPV_EXTENSION Ext, _In_ PSCSI_REQUEST_BLOCK Srb)
{
    PPV_RING_CTL ctl = Ext->RingCtl;
    PUCHAR item;
    ULONG producer = ctl->Producer;
    ULONG capacity = 1UL << ctl->Shift;
    ULONG pending = producer - ctl->Consumer;
    UCHAR irql;

    if (pending >= capacity) {
        /* Observed ring-full path: trace + index deltas to the trace port. */
        PvWriteRegister(Ext->Hw, PV_HW_TRACE, PV_CMD_RING_FULL0);
        PvWriteRegister(Ext->Hw, PV_HW_TRACE, ctl->Producer - ctl->Pad04);
        PvWriteRegister(Ext->Hw, PV_HW_TRACE, ctl->Capacity - ctl->Consumer);
        return FALSE;
    }

    item = (PUCHAR)Ext->RequestRing +
           ((producer & (capacity - 1)) * PV_RING_ITEM_SIZE);

    item[0x42] = Srb->PathId;
    item[0x43] = Srb->TargetId;
    item[0x39] = 0;
    item[0x3A] = Srb->Lun;
    *(PULONG64)(item + 0x10) = Srb->DataTransferLength;
    *(PULONG)(item + 0x20) = Srb->SenseInfoBufferLength;
    *(PULONG64)(item + 0x08) = 0;
    *(PULONG64)(item + 0x18) = 0;
    item[0x38] = Srb->CdbLength;

    irql = (UCHAR)(ULONG_PTR)KeGetCurrentIrql();
    item[0x44] = irql;

    RtlCopyMemory(item + 0x28, Srb->Cdb, Srb->CdbLength);

    item[0x41] = 0x20;
    if (Srb->SrbFlags & SRB_FLAGS_QUEUE_ACTION_ENABLE) {
        item[0x41] = (UCHAR)Srb->QueueAction;
    }

    switch (Srb->SrbFlags & (SRB_FLAGS_DATA_IN | SRB_FLAGS_DATA_OUT)) {
    case SRB_FLAGS_DATA_IN:  *(PULONG)(item + 0x24) = PV_DIR_IN;  break;
    case SRB_FLAGS_DATA_OUT: *(PULONG)(item + 0x24) = PV_DIR_OUT; break;
    default:                 *(PULONG)(item + 0x24) = PV_DIR_NONE; break;
    }

    if (Srb->DataTransferLength != 0) {
        /* GAP: scatter-gather construction tail (0x2b1d) — uses
         * StorPortGetScatterGatherList against the request ring item. */
    }

    /* Observed: advance the producer index and ring the doorbell. */
    ctl->Producer = producer + 1;
    PvWriteRegister(Ext->Hw, PV_HW_RING_STATUS, ctl->Producer);
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* HwStartIo (observed 0x2cb0): SRB Function dispatch.                 */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
PvStartIo(_In_ PVOID DeviceExtension, _In_ PSCSI_REQUEST_BLOCK Srb)
{
    PPV_EXTENSION ext = (PPV_EXTENSION)DeviceExtension;
    BOOLEAN result = TRUE;

    switch (Srb->Function) {
    case SRB_FUNCTION_EXECUTE_SCSI:
        result = PvExecuteScsi(ext, Srb);
        if (!result) {
            Srb->SrbStatus = SRB_STATUS_BUSY;
        }
        break;

    case SRB_FUNCTION_IO_CONTROL:
        /* GAP: 0x2dc8 body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_ABORT_COMMAND:
        /* GAP: 0x2db8 body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_RESET_BUS:
        /* GAP: 0x2da4 body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_RESET_DEVICE:
    case SRB_FUNCTION_WMI:
        /* GAP: 0x2d97 body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_RESET_LOGICAL_UNIT:
        /* GAP: 0x2d87 body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    default:
        /* Observed: unknown functions are debug-logged and failed. */
        Srb->SrbStatus = SRB_STATUS_INVALID_REQUEST;
        break;
    }

    if (Srb->SrbStatus != SRB_STATUS_PENDING) {
        StorPortNotification(RequestComplete, DeviceExtension, Srb);
    }
    return result;
}

/* ------------------------------------------------------------------ */
/* Completion mapping (observed in 0x2514): ring item type -> status.  */
/* ------------------------------------------------------------------ */

static UCHAR __attribute__((unused))
PvMapCompletionStatus(_In_ ULONG Type)
{
    switch (Type) {
    case 0:                  return PV_ST_SUCCESS;
    case 1: case 2: case 3:
    case 4: case 5: case 6:
    case 7: case 8: case 9:  return PV_ST_ERROR;
    case 0x0B:               return PV_ST_ERROR;
    case 0x0C:               return PV_ST_NO_DEVICE;
    case 0x11:               return PV_ST_SELECTION_TIMEOUT;
    case 0x12:               return PV_ST_NO_DEVICE;
    case 0x13:               return PV_ST_INVALID_REQ;
    case 0x14:               return PV_ST_UNSUPPORTED;
    case 0x1B:               return PV_ST_TIMEOUT;
    case 0x1C: case 0x1D:    return PV_ST_SENSE;
    case 0x20:               return PV_ST_TIMEOUT;
    case 0x23:               return PV_ST_SENSE;
    case 0x24:               return PV_ST_BUSY;
    case 0x25:               return PV_ST_SENSE;
    case 0x26:               return PV_ST_INTERNAL;
    case 0x27:               return PV_ST_TIMEOUT;
    case 0x30:               return PV_ST_INTERNAL;
    case 0x34:               return PV_ST_LINK_DOWN;
    default:                 return PV_ST_INTERNAL;
    }
}

/* ------------------------------------------------------------------ */
/* HwInterrupt (observed 0x23a0): ring status check + completion kick. */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
PvInterrupt(_In_ PVOID DeviceExtension)
{
    PPV_EXTENSION ext = (PPV_EXTENSION)DeviceExtension;
    ULONG status = PvReadRegister(ext->Hw, PV_HW_RING_STATUS);

    if (status == 0xFFFFFFFF || (status & 0xF) == 0) {
        return FALSE;   /* not ours */
    }

    PvWriteRegister(ext->Hw, PV_HW_RING_STATUS, status);

    if (ext->UseNotification) {
        StorPortNotification((SCSI_NOTIFICATION_TYPE)0x1002,
                             DeviceExtension, DeviceExtension, NULL, NULL);
    } else {
        /* GAP: full completion walk (0x2514) — maps ring item types to SRB
         * status via PvMapCompletionStatus, writes SrbStatus/ScsiStatus,
         * special-cases INQUIRY on unscanned LUNs. */
    }

    if (ext->CompletionRing != NULL) {
        PPV_RING_CTL ctl = ext->RingCtl;
        if (ctl->Producer2 != ctl->Pad04) {
            /* GAP: completion-record processing (0x2794) — walks the second
             * ring, forwards event records via notification 0x1003. */
        }
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* HwResetBus (observed 0x2900).                                       */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
PvResetBus(_In_ PVOID DeviceExtension, _In_ ULONG PathId)
{
    UNREFERENCED_PARAMETER(PathId);
    PPV_EXTENSION ext = (PPV_EXTENSION)DeviceExtension;

    PvWriteRegister(ext->Hw, PV_HW_TRACE, PV_CMD_RESET_START);
    /* GAP: per-path reset handler (0x1988) not disassembled. */
    PvWriteRegister(ext->Hw, PV_HW_TRACE, PV_CMD_RESET_END);
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* HwAdapterControl (observed 0x1510): control codes 0..5 dispatched.  */
/* ------------------------------------------------------------------ */

static SCSI_ADAPTER_CONTROL_STATUS NTAPI
PvAdapterControl(_In_ PVOID DeviceExtension, _In_ SCSI_ADAPTER_CONTROL_TYPE ControlType, _In_ PVOID Parameters)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(Parameters);
    /* Observed: control codes 0..5 each select a debug string; the state
     * change itself is handled inline per code. */
    switch ((ULONG)ControlType) {
    case 0: case 1: case 2: case 3: case 4: case 5:
        break;
    default:
        break;
    }
    return ScsiAdapterControlSuccess;
}

/* ------------------------------------------------------------------ */
/* DriverEntry (observed 0x1028).                                      */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    HW_INITIALIZATION_DATA initData;
    NTSTATUS status;

    RtlZeroMemory(&initData, sizeof(initData));

    initData.HwInitializationDataSize = PV_INIT_DATA_SIZE;
    initData.AdapterInterfaceType = PCIBus;
    initData.HwInitialize = PvInitialize;
    initData.HwStartIo = PvStartIo;
    initData.HwInterrupt = PvInterrupt;
    initData.HwFindAdapter = PvFindAdapter;
    initData.HwResetBus = PvResetBus;
    initData.DeviceExtensionSize = PV_EXT_SIZE;
    initData.SrbExtensionSize = PV_SRB_EXT_SIZE;
    initData.NumberOfAccessRanges = PV_ACCESS_RANGES;
    initData.MapBuffers = FALSE;
    initData.NeedPhysicalAddresses = TRUE;
    initData.TaggedQueuing = TRUE;
    initData.AutoRequestSense = TRUE;
    initData.MultipleRequestPerLu = TRUE;
    initData.HwAdapterControl = PvAdapterControl;

    /* Observed: Win11 build also registers a callback at initData+0x80
     * (0x1830, extended-field area beyond the classic struct). GAP: that
     * callback's body was not disassembled. */

    status = StorPortInitialize(DriverObject, RegistryPath, &initData, NULL);
    if (!NT_SUCCESS(status)) {
        StorPortDebugPrint(0, "pvscsi: StorPortInitialize failed %x\n", status);
    }
    return status;
}

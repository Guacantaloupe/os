/*
 * stexstor.c — Clean-room C reimplementation of Promise's stexstor.sys
 *              (STEX storage controller storport miniport, x64, analyzed
 *              from Windows 11 24H2/25H2 shipping binary, WHQL countersigned)
 *
 * Methodology: black-box static analysis only (objdump). No vendor/Microsoft
 * source or decompiler output used. Evidence: ../../analysis/stexstor_analysis.md
 *
 * Verified behavior contract (all from disassembly):
 *  - DriverEntry: builds a 0xCC-byte HW_INITIALIZATION_DATA (Win11 extended
 *    layout), reads stexstor parameters via RtlQueryRegistryValues, computes
 *    extension sizes through a model helper, registers once.
 *  - Callbacks: Initialize 0x11f90, StartIo 0x124e0, Interrupt 0x127dc,
 *    FindAdapter 0x11c80, ResetBus 0x11fe0, AdapterControl 0x12bb8.
 *  - HwFindAdapter: maps the BAR via a helper (0x117cc); on success sets
 *    MaximumTransferLength 0x20000 and per-chip scatter/gather limits
 *    (chip type ext+0x84: 5 -> 0x26, 2 -> 0x20, else 0x21).
 *  - HwStartIo: already-completed SRBs (status 0x55) short-circuit; LUN
 *    0xFF rejected (0x0A); before the adapter is ready (ext->0xC0==0) the
 *    first SRB is held (ext->0xB8) and used to trigger adapter init plus
 *    StorPortReady/StorPortDeviceReady notifications; subsequent SRBs while
 *    busy (ext->0xC4, held SRB ext->0xD0) get SRB_STATUS_BUSY. Then a
 *    Function switch: EXECUTE_SCSI, IO_CONTROL, SHUTDOWN, FLUSH, RESET_DEVICE
 *    and friends.
 *
 * Documented gaps (marked inline): EXECUTE_SCSI register programming,
 * IO_CONTROL/reset handler bodies, interrupt body (0x127dc), AdapterControl
 * body (0x12bb8), model size helper (0x12c6c), BAR helper (0x117cc).
 */

#include <ddk/ntddk.h>
#include <ddk/srb.h>

/* StorPort entry points (declared manually; see pvscsi.c for why). */
VOID NTAPI StorPortNotification(SCSI_NOTIFICATION_TYPE NotificationType, PVOID HwDeviceExtension, ...);
VOID __cdecl StorPortDebugPrint(ULONG DebugPrintLevel, PCSTR DebugMessage, ...);
NTSTATUS NTAPI StorPortInitialize(PVOID Argument1, PVOID Argument2,
                                  PHW_INITIALIZATION_DATA HwInitializationData,
                                  PVOID HwContext);
PVOID NTAPI StorPortGetDeviceBase(PVOID HwDeviceExtension, INTERFACE_TYPE BusType,
                                  ULONG SystemIoBusNumber, PVOID BaseIoAddress,
                                  ULONG NumberOfBytes, BOOLEAN InIoSpace);
VOID NTAPI StorPortReady(PVOID HwDeviceExtension);
VOID NTAPI StorPortDeviceReady(PVOID HwDeviceExtension, ULONG PathId, ULONG TargetId, ULONG Lun);
ULONG NTAPI StorPortGetBusData(PVOID HwDeviceExtension, ULONG BusDataType,
                               ULONG SystemIoBusNumber, ULONG SlotNumber,
                               PVOID Buffer, ULONG Offset, ULONG Length);

#define STEX_FIND_SUCCESS     0
#define STEX_FIND_NOT_PRESENT 2

/* Observed extension offsets. */
#define STEX_EXT_BAR        0x30    /* mapped register base */
#define STEX_EXT_CHIPTYPE   0x84
#define STEX_EXT_HOLD_SRB   0xB8    /* SRB held during first-init */
#define STEX_EXT_READY      0xC0    /* adapter initialized flag */
#define STEX_EXT_BUSY       0xC4    /* busy flag */
#define STEX_EXT_BUSY_SRB   0xD0    /* the SRB that owns the busy state */

/* ------------------------------------------------------------------ */
/* HwFindAdapter (observed 0x11c80)                                    */
/* ------------------------------------------------------------------ */

static ULONG NTAPI
StexFindAdapter(_In_ PVOID DeviceExtension,
                _In_ PVOID HwContext,
                _In_ PVOID BusInformation,
                _In_ PCHAR ArgumentString,
                _In_ PPORT_CONFIGURATION_INFORMATION ConfigInfo,
                _In_ PBOOLEAN Again)
{
    PUCHAR ext = (PUCHAR)DeviceExtension;
    ULONG chipType;

    UNREFERENCED_PARAMETER(HwContext);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ArgumentString);

    /* Observed: *Again = TRUE. */
    *Again = TRUE;

    /* GAP: BAR mapping helper (0x117cc) — maps the register base into
     * ext+0x30. */
    if (ext[STEX_EXT_BAR] == 0) {
        return STEX_FIND_NOT_PRESENT;
    }

    *(PULONG)(ext + 0xC4) = 0;
    *(PUSHORT)(ext + 0xC8) = 0x78;

    /* Observed ConfigInfo writes. */
    ConfigInfo->MaximumTransferLength = 0x20000;

    chipType = *(PULONG)(ext + STEX_EXT_CHIPTYPE);
    if (ConfigInfo->NumberOfPhysicalBreaks == 0) {
        if (chipType == 5) {
            ConfigInfo->NumberOfPhysicalBreaks = 0x26;
        } else {
            ConfigInfo->NumberOfPhysicalBreaks = (chipType != 2) ? 0x21 : 0x20;
        }
    }

    /* Observed: ConfigInfo->0x30 = 3; byte fields 0x48=1, 0x57=0, 0x91=0. */
    ConfigInfo->AutoRequestSense = TRUE;

    return STEX_FIND_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* HwInitialize (observed 0x11f90 — body GAP)                          */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
StexInitialize(_In_ PVOID DeviceExtension)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    /* GAP: adapter initialization body not disassembled. */
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* HwStartIo (observed 0x124e0)                                        */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
StexStartIo(_In_ PVOID DeviceExtension, _In_ PSCSI_REQUEST_BLOCK Srb)
{
    PUCHAR ext = (PUCHAR)DeviceExtension;
    BOOLEAN result = TRUE;

    /* Observed: SRBs already stamped 0x55 short-circuit as busy. */
    if (Srb->SrbStatus == 0x55) {
        Srb->SrbStatus = SRB_STATUS_BUSY;
        StorPortNotification(RequestComplete, DeviceExtension, Srb);
        return TRUE;
    }

    /* Observed: LUN 0xFF is rejected. */
    if (Srb->Lun == 0xFF) {
        Srb->SrbStatus = SRB_STATUS_NO_DEVICE;
        StorPortNotification(RequestComplete, DeviceExtension, Srb);
        return TRUE;
    }

    if (*(PULONG)(ext + STEX_EXT_READY) == 0) {
        /* Observed first-SRB init path: hold the SRB and bring the adapter
         * up, then report readiness by path/target/lun. */
        if (*(PVOID *)(ext + STEX_EXT_HOLD_SRB) == NULL) {
            *(PVOID *)(ext + STEX_EXT_HOLD_SRB) = Srb;
            /* GAP: adapter bring-up (0x12db4) not disassembled. */
            Srb->SrbStatus = SRB_STATUS_SUCCESS;
            if (Srb->PathId == 0xFF) {
                StorPortReady(DeviceExtension);
            } else {
                StorPortDeviceReady(DeviceExtension, Srb->PathId, Srb->TargetId, Srb->Lun);
            }
            return TRUE;
        }
        Srb->SrbStatus = SRB_STATUS_BUSY;
        StorPortNotification(RequestComplete, DeviceExtension, Srb);
        return TRUE;
    }

    /* Observed busy gate: while ext->0xC4 is set, every SRB except the one
     * parked at ext->0xD0 is rejected busy. */
    if (*(PULONG)(ext + STEX_EXT_BUSY) != 0 && Srb != *(PSCSI_REQUEST_BLOCK *)(ext + STEX_EXT_BUSY_SRB)) {
        Srb->SrbStatus = SRB_STATUS_BUSY;
        StorPortNotification(RequestComplete, DeviceExtension, Srb);
        return TRUE;
    }

    switch (Srb->Function) {
    case SRB_FUNCTION_EXECUTE_SCSI:
        /* GAP: register-level submission (0x125f1) not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_IO_CONTROL:
        /* GAP: 0x1267f body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_SHUTDOWN:
        /* GAP: 0x1263b body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_FLUSH:
        /* GAP: 0x125e5 body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_RESET_DEVICE:
        /* GAP: 0x12781 body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    default:
        Srb->SrbStatus = SRB_STATUS_INVALID_REQUEST;
        break;
    }

    if (Srb->SrbStatus != SRB_STATUS_PENDING) {
        StorPortNotification(RequestComplete, DeviceExtension, Srb);
    }
    return result;
}

/* ------------------------------------------------------------------ */
/* HwInterrupt / HwResetBus / HwAdapterControl (bodies GAP)            */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
StexInterrupt(_In_ PVOID DeviceExtension)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    /* GAP: interrupt body (0x127dc) not disassembled. */
    return FALSE;
}

static BOOLEAN NTAPI
StexResetBus(_In_ PVOID DeviceExtension, _In_ ULONG PathId)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(PathId);
    /* GAP: reset body (0x11fe0) not disassembled. */
    return TRUE;
}

static SCSI_ADAPTER_CONTROL_STATUS NTAPI
StexAdapterControl(_In_ PVOID DeviceExtension, _In_ SCSI_ADAPTER_CONTROL_TYPE ControlType, _In_ PVOID Parameters)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(ControlType);
    UNREFERENCED_PARAMETER(Parameters);
    /* GAP: 0x12bb8 body not disassembled. */
    return ScsiAdapterControlSuccess;
}

/* ------------------------------------------------------------------ */
/* DriverEntry (observed 0x11984).                                     */
/* ------------------------------------------------------------------ */

/* Observed: extension sizes come from a model helper (0x12c6c) called with
 * indices 0/1/2 and combined with 0x578 / 0x450. GAP: helper body. */
static ULONG
StexQueryModelSize(_In_ ULONG Index)
{
    UNREFERENCED_PARAMETER(Index);
    return 0;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    HW_INITIALIZATION_DATA initData;
    NTSTATUS status;

    /* Observed: 0xCC-byte struct, PCIBus, computed extension sizes. */
    RtlZeroMemory(&initData, sizeof(initData));
    initData.HwInitializationDataSize = 0xCC;
    initData.AdapterInterfaceType = PCIBus;
    initData.HwInitialize = StexInitialize;
    initData.HwStartIo = StexStartIo;
    initData.HwInterrupt = StexInterrupt;
    initData.HwFindAdapter = StexFindAdapter;
    initData.HwResetBus = StexResetBus;
    initData.DeviceExtensionSize = StexQueryModelSize(0) + 0x578;
    initData.SrbExtensionSize = StexQueryModelSize(2) + 0x450;
    initData.HwAdapterControl = StexAdapterControl;

    /* Observed: stexstor parameters read via RtlQueryRegistryValues before
     * registration; globals g_0x161f0=2, g_0x161d0=(RegistryPath==NULL). */

    status = StorPortInitialize(DriverObject, RegistryPath, &initData, NULL);
    if (!NT_SUCCESS(status)) {
        StorPortDebugPrint(0, "stexstor: StorPortInitialize failed %x\n", status);
    }
    return status;
}

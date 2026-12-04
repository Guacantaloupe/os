/*
 * sisraid2.c — Clean-room C reimplementation of SiS's SiSRaid2.sys
 *              (PCI RAID storport miniport, x64, analyzed from Windows 11
 *              24H2/25H2 shipping binary, Microsoft WHQL countersigned)
 *
 * Methodology: black-box static analysis only (objdump). No vendor/Microsoft
 * source or decompiler output used. Evidence: ../../analysis/sisraid2_analysis.md
 *
 * What the driver is: a classic PCI RAID miniport for SiS 96x/118x RAID
 * controllers (vendor 0x1039). It registers twice with StorPortInitialize —
 * once per supported device ID ("1182" and "0182").
 *
 * Verified behavior contract (all from disassembly):
 *  - DriverEntry: builds a 0x88-byte HW_INITIALIZATION_DATA (classic srb.h
 *    layout), VendorId "1039", DeviceId "1182" then "0182"; two
 *    StorPortInitialize calls, returns the worse status.
 *  - Callbacks: Initialize 0x14074, StartIo 0x17450, Interrupt 0x16828,
 *    FindAdapter 0x14160, ResetBus 0x13b2c, AdapterControl 0x12574.
 *    DeviceExtensionSize 0x1668, SpecificLuExtensionSize 8,
 *    SrbExtensionSize 0x2E8, 6 access ranges, MapBuffers=2,
 *    NeedPhysicalAddresses/TaggedQueuing/AutoRequestSense/
 *    MultipleRequestPerLu all TRUE.
 *  - HwFindAdapter: reads PCI config dword 0 (vendor/device) via
 *    StorPortGetBusData into ext+0x814; accepts six IDs:
 *    0x1801039, 0x1811039, 0x1821039, 0x1831039, 0x11821039, 0x11831039;
 *    otherwise NOT_PRESENT.
 *  - HwStartIo: queue-depth gate (ext->0x1440 count vs ext->0x1660 limit)
 *    -> SRB_STATUS_BUSY; then Function switch: EXECUTE_SCSI, IO_CONTROL,
 *    SHUTDOWN, FLUSH, ABORT_COMMAND, RESET_BUS, RESET_DEVICE; unknown ->
 *    SRB_STATUS_INVALID_REQUEST. RESET_DEVICE walks the per-target table
 *    (ext+0x992, stride 0x50) and per-LUN table (ext+0x9C4, LUN ext 0x258).
 *
 * Documented gaps (marked inline): EXECUTE_SCSI register programming,
 * IO_CONTROL payload, reset/power handler bodies, interrupt handler body,
 * AdapterControl body, the extended callback at initData+0x80.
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
ULONG NTAPI StorPortGetBusData(PVOID HwDeviceExtension, ULONG BusDataType,
                               ULONG SystemIoBusNumber, ULONG SlotNumber,
                               PVOID Buffer, ULONG Offset, ULONG Length);
VOID NTAPI StorPortStallExecution(ULONG Microseconds);

#define SIS_FIND_SUCCESS     0
#define SIS_FIND_NOT_PRESENT 2

/* Observed extension offsets. */
#define SIS_EXT_PCICONF     0x814   /* PCI vendor/device dword */
#define SIS_EXT_BUSNUM      0x914
#define SIS_EXT_SLOT        0x918
#define SIS_EXT_QCOUNT      0x1440  /* outstanding request count (byte) */
#define SIS_EXT_QLIMIT      0x1660  /* queue limit (byte) */
#define SIS_EXT_TARGET_TBL  0x992   /* per-target table, stride 0x50 */
#define SIS_EXT_LUN_TBL     0x9C4   /* per-LUN table, stride 0x50 */
#define SIS_LUN_EXT_SIZE    0x258
#define SIS_TARGET_STRIDE   0x50

/* Accepted PCI vendor/device dwords (observed compare chain). */
static const ULONG SisAcceptedIds[] = {
    0x1801039, 0x1811039, 0x1821039, 0x1831039, 0x11821039, 0x11831039
};

/* ------------------------------------------------------------------ */
/* HwFindAdapter (observed 0x14160)                                    */
/* ------------------------------------------------------------------ */

static ULONG NTAPI
SisFindAdapter(_In_ PVOID DeviceExtension,
               _In_ PVOID HwContext,
               _In_ PVOID BusInformation,
               _In_ PCHAR ArgumentString,
               _In_ PPORT_CONFIGURATION_INFORMATION ConfigInfo,
               _In_ PBOOLEAN Again)
{
    PUCHAR ext = (PUCHAR)DeviceExtension;
    ULONG id = 0;
    ULONG i;

    UNREFERENCED_PARAMETER(HwContext);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ArgumentString);
    UNREFERENCED_PARAMETER(Again);

    *(PULONG)(ext + SIS_EXT_BUSNUM) = ConfigInfo->SystemIoBusNumber;
    *(PULONG)(ext + SIS_EXT_SLOT) = ConfigInfo->SlotNumber;

    /* Observed: read PCI config offset 0 (4 bytes) into ext+0x814. */
    if (StorPortGetBusData(DeviceExtension, 0 /* PCI Configuration */,
                           ConfigInfo->SystemIoBusNumber,
                           ConfigInfo->SlotNumber,
                           ext + SIS_EXT_PCICONF, 0, sizeof(ULONG)) != sizeof(ULONG)) {
        return SIS_FIND_NOT_PRESENT;
    }

    id = *(PULONG)(ext + SIS_EXT_PCICONF);
    for (i = 0; i < RTL_NUMBER_OF(SisAcceptedIds); i++) {
        if (id == SisAcceptedIds[i]) {
            /* Observed: shr eax,16 — device id drives per-chip setup. */
            return SIS_FIND_SUCCESS;
        }
    }
    return SIS_FIND_NOT_PRESENT;
}

/* ------------------------------------------------------------------ */
/* HwInitialize (observed 0x14074 — body GAP)                          */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
SisInitialize(_In_ PVOID DeviceExtension)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    /* GAP: adapter initialization body (register programming) not disassembled. */
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* HwStartIo (observed 0x17450)                                        */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
SisStartIo(_In_ PVOID DeviceExtension, _In_ PSCSI_REQUEST_BLOCK Srb)
{
    PUCHAR ext = (PUCHAR)DeviceExtension;
    UCHAR count = ext[SIS_EXT_QCOUNT];
    UCHAR limit = ext[SIS_EXT_QLIMIT];
    BOOLEAN result = TRUE;

    /* Observed queue-depth gate. */
    if (count >= (UCHAR)(limit - 1)) {
        Srb->SrbStatus = SRB_STATUS_BUSY;
        StorPortNotification(RequestComplete, DeviceExtension, Srb);
        return TRUE;
    }
    ext[SIS_EXT_QCOUNT] = count + 1;

    switch (Srb->Function) {
    case SRB_FUNCTION_EXECUTE_SCSI:
        /* GAP: register-level command submission (0x17a13) not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_IO_CONTROL:
        /* GAP: 0x178ae body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_SHUTDOWN:
    case SRB_FUNCTION_FLUSH:
    case SRB_FUNCTION_ABORT_COMMAND:
        /* GAP: 0x176ff/0x178a6 bodies not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_RESET_BUS:
        /* GAP: 0x176be body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_RESET_DEVICE: {
        /* Observed: per-target/LUN walk before reset. */
        UCHAR target = Srb->TargetId;
        PUCHAR targetEntry = ext + SIS_EXT_TARGET_TBL + target * SIS_TARGET_STRIDE;
        if (targetEntry[0] != 0) {
            /* GAP: reset action body (0x1769e/0x1767a) not disassembled. */
        }
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;
    }

    default:
        Srb->SrbStatus = SRB_STATUS_INVALID_REQUEST;
        result = TRUE;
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
SisInterrupt(_In_ PVOID DeviceExtension)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    /* GAP: interrupt handler body (0x16828) not disassembled. */
    return FALSE;
}

static BOOLEAN NTAPI
SisResetBus(_In_ PVOID DeviceExtension, _In_ ULONG PathId)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(PathId);
    /* GAP: reset body (0x13b2c) not disassembled. */
    return TRUE;
}

static SCSI_ADAPTER_CONTROL_STATUS NTAPI
SisAdapterControl(_In_ PVOID DeviceExtension, _In_ SCSI_ADAPTER_CONTROL_TYPE ControlType, _In_ PVOID Parameters)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(ControlType);
    UNREFERENCED_PARAMETER(Parameters);
    /* GAP: 0x12574 body not disassembled. */
    return ScsiAdapterControlSuccess;
}

/* ------------------------------------------------------------------ */
/* DriverEntry (observed 0x181e0): two registrations.                  */
/* ------------------------------------------------------------------ */

static VOID
SisBuildInitData(_Out_ PHW_INITIALIZATION_DATA InitData, _In_ PCSTR DeviceId)
{
    static const CHAR vendorId[] = "1039";

    RtlZeroMemory(InitData, 0x88);
    InitData->HwInitializationDataSize = 0x88;
    InitData->AdapterInterfaceType = PCIBus;
    InitData->HwInitialize = SisInitialize;
    InitData->HwStartIo = SisStartIo;
    InitData->HwInterrupt = SisInterrupt;
    InitData->HwFindAdapter = SisFindAdapter;
    InitData->HwResetBus = SisResetBus;
    InitData->DeviceExtensionSize = 0x1668;
    InitData->SpecificLuExtensionSize = 8;
    InitData->SrbExtensionSize = 0x2E8;
    InitData->NumberOfAccessRanges = 6;
    /* Observed raw bytes: MapBuffers slot = 2, the rest TRUE. */
    InitData->MapBuffers = (BOOLEAN)2;
    InitData->NeedPhysicalAddresses = TRUE;
    InitData->TaggedQueuing = TRUE;
    InitData->AutoRequestSense = TRUE;
    InitData->MultipleRequestPerLu = TRUE;
    InitData->VendorIdLength = 4;
    InitData->VendorId = (PVOID)vendorId;
    InitData->DeviceIdLength = 4;
    InitData->DeviceId = (PVOID)DeviceId;
    InitData->HwAdapterControl = SisAdapterControl;
    /* Observed: one more qword at initData+0x80 (0x17330, extended field). */
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    HW_INITIALIZATION_DATA initData;
    static const CHAR deviceId1[] = "1182";
    static const CHAR deviceId2[] = "0182";
    NTSTATUS status1, status2;

    /* Observed: register once per device ID, return the worse status. */
    SisBuildInitData(&initData, deviceId1);
    status1 = StorPortInitialize(DriverObject, RegistryPath, &initData, NULL);

    SisBuildInitData(&initData, deviceId2);
    status2 = StorPortInitialize(DriverObject, RegistryPath, &initData, NULL);

    return (status1 < status2) ? status1 : status2;
}

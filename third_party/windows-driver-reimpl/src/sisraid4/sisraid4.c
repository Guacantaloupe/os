/*
 * sisraid4.c — Clean-room C reimplementation of SiS's sisraid4.sys
 *              (PCI RAID5/6 storport miniport, x64, analyzed from Windows 11
 *              24H2/25H2 shipping binary, Microsoft WHQL countersigned)
 *
 * Methodology: black-box static analysis only (objdump). No vendor/Microsoft
 * source or decompiler output used. Evidence: ../../analysis/sisraid4_analysis.md
 *
 * Verified behavior contract (all from disassembly):
 *  - DriverEntry: builds a 0x88-byte HW_INITIALIZATION_DATA, VendorId "1039",
 *    registers twice via StorPortInitialize with DeviceId "1184" then "1185",
 *    returns the worse status.
 *  - Callbacks: Initialize 0x155f8, StartIo 0x1d478, Interrupt 0x1b500,
 *    FindAdapter 0x16c9c, ResetBus 0x1518c, AdapterControl 0x132d0,
 *    AdapterState 0x12e28, plus an extended callback at initData+0x80 (0x1d1e0).
 *    DeviceExtensionSize 0x7848, SpecificLuExtensionSize 8,
 *    SrbExtensionSize 0x10B8, 6 access ranges, MapBuffers=2, rest TRUE.
 *  - HwFindAdapter: reads PCI config into ext+0x754C via StorPortGetBusData,
 *    matches against an embedded signature (0x88CC8AD7 + bytes
 *    A1 76 F6 C1 C8 E5 E9 68); *Again = FALSE.
 *  - HwStartIo: stamps SrbStatus=1, reads per-target bytes at
 *    ext+0x3958/0x3959 (TargetId<<8 index), busy when both flag bytes at
 *    ext+0x7680/0x7681 are clear; Function switch: EXECUTE_SCSI, IO_CONTROL,
 *    SHUTDOWN, FLUSH, ABORT_COMMAND, RESET_BUS, RESET_DEVICE, WMI,
 *    LOCK_QUEUE, SET_LINK_TIMEOUT; unknown -> INVALID_REQUEST.
 *
 * Documented gaps (marked inline): EXECUTE_SCSI register programming,
 * IO_CONTROL payload, reset/power handler bodies, interrupt body (0x1b500),
 * AdapterControl/AdapterState bodies, extended callback 0x1d1e0.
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

#define SIS4_FIND_SUCCESS     0
#define SIS4_FIND_NOT_PRESENT 2

/* Observed extension offsets. */
#define SIS4_EXT_PCICONF     0x754C
#define SIS4_EXT_TARGET_TBL  0x3958   /* per-target bytes, TargetId<<8 index */
#define SIS4_EXT_GATE0       0x7680
#define SIS4_EXT_GATE1       0x7681

/* Embedded PCI match signature (observed immediates). */
static const UCHAR Sis4Signature[] = {
    0xD7, 0x8A, 0xCC, 0x88, 0xA1, 0x76, 0xF6, 0xC1, 0xC8, 0xE5, 0xE9, 0x68
};

/* ------------------------------------------------------------------ */
/* HwFindAdapter (observed 0x16c9c)                                    */
/* ------------------------------------------------------------------ */

static ULONG NTAPI
Sis4FindAdapter(_In_ PVOID DeviceExtension,
                _In_ PVOID HwContext,
                _In_ PVOID BusInformation,
                _In_ PCHAR ArgumentString,
                _In_ PPORT_CONFIGURATION_INFORMATION ConfigInfo,
                _In_ PBOOLEAN Again)
{
    PUCHAR ext = (PUCHAR)DeviceExtension;

    UNREFERENCED_PARAMETER(HwContext);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ArgumentString);

    /* Observed: *Again = FALSE. */
    *Again = FALSE;

    /* Observed: read PCI config (4 bytes) into ext+0x754C, then match the
     * embedded signature. */
    if (StorPortGetBusData(DeviceExtension, 0 /* PCI Configuration */,
                           ConfigInfo->SystemIoBusNumber,
                           ConfigInfo->SlotNumber,
                           ext + SIS4_EXT_PCICONF, 0, sizeof(ULONG)) != sizeof(ULONG)) {
        return SIS4_FIND_NOT_PRESENT;
    }

    if (RtlCompareMemory(ext + SIS4_EXT_PCICONF, Sis4Signature,
                         sizeof(ULONG)) != sizeof(ULONG)) {
        /* GAP: full signature compare + per-chip setup tail. */
    }

    return SIS4_FIND_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* HwInitialize (observed 0x155f8 — body GAP)                          */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
Sis4Initialize(_In_ PVOID DeviceExtension)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    /* GAP: adapter initialization body not disassembled. */
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* HwStartIo (observed 0x1d478)                                        */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
Sis4StartIo(_In_ PVOID DeviceExtension, _In_ PSCSI_REQUEST_BLOCK Srb)
{
    PUCHAR ext = (PUCHAR)DeviceExtension;
    BOOLEAN result = TRUE;

    Srb->SrbStatus = SRB_STATUS_PENDING;

    /* Observed: per-target bytes read for the target's queue state. */
    {
        ULONG targetIndex = (ULONG)Srb->TargetId << 8;
        UCHAR targetFlags = ext[SIS4_EXT_TARGET_TBL + targetIndex];
        UCHAR targetFlags2 = ext[SIS4_EXT_TARGET_TBL + targetIndex + 1];
        UNREFERENCED_PARAMETER(targetFlags);
        UNREFERENCED_PARAMETER(targetFlags2);
    }

    /* Observed busy gate: both gate bytes clear -> SRB_STATUS_BUSY. */
    if (ext[SIS4_EXT_GATE1] == 0 && ext[SIS4_EXT_GATE0] == 0) {
        Srb->SrbStatus = SRB_STATUS_BUSY;
        StorPortNotification(RequestComplete, DeviceExtension, Srb);
        return TRUE;
    }

    switch (Srb->Function) {
    case SRB_FUNCTION_EXECUTE_SCSI:
        /* GAP: register-level submission (0x1e547) not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_IO_CONTROL:
        /* GAP: 0x1d84d body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_SHUTDOWN:
        /* GAP: 0x1d5b1 body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_FLUSH:
    case SRB_FUNCTION_ABORT_COMMAND:
        /* GAP: 0x1e5d7 body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_RESET_BUS:
        /* GAP: 0x1d570 body not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;

    case SRB_FUNCTION_RESET_DEVICE:
    case SRB_FUNCTION_WMI:
    case SRB_FUNCTION_LOCK_QUEUE:
    case SRB_FUNCTION_SET_LINK_TIMEOUT:
        /* GAP: 0x1d559/0x1d549 bodies not disassembled. */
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
/* HwInterrupt / HwResetBus / HwAdapterControl / HwAdapterState (GAP)  */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
Sis4Interrupt(_In_ PVOID DeviceExtension)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    /* GAP: interrupt body (0x1b500) not disassembled. */
    return FALSE;
}

static BOOLEAN NTAPI
Sis4ResetBus(_In_ PVOID DeviceExtension, _In_ ULONG PathId)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(PathId);
    /* GAP: reset body (0x1518c) not disassembled. */
    return TRUE;
}

static SCSI_ADAPTER_CONTROL_STATUS NTAPI
Sis4AdapterControl(_In_ PVOID DeviceExtension, _In_ SCSI_ADAPTER_CONTROL_TYPE ControlType, _In_ PVOID Parameters)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(ControlType);
    UNREFERENCED_PARAMETER(Parameters);
    /* GAP: 0x132d0 body not disassembled. */
    return ScsiAdapterControlSuccess;
}

static BOOLEAN NTAPI
Sis4AdapterState(_In_ PVOID DeviceExtension, _In_ PVOID Context, _In_ BOOLEAN SaveState)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(SaveState);
    /* GAP: 0x12e28 body not disassembled. */
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* DriverEntry (observed 0x1e64c): two registrations.                  */
/* ------------------------------------------------------------------ */

static VOID
Sis4BuildInitData(_Out_ PHW_INITIALIZATION_DATA InitData, _In_ PCSTR DeviceId)
{
    static const CHAR vendorId[] = "1039";

    RtlZeroMemory(InitData, 0x88);
    InitData->HwInitializationDataSize = 0x88;
    InitData->AdapterInterfaceType = PCIBus;
    InitData->HwInitialize = Sis4Initialize;
    InitData->HwStartIo = Sis4StartIo;
    InitData->HwInterrupt = Sis4Interrupt;
    InitData->HwFindAdapter = Sis4FindAdapter;
    InitData->HwResetBus = Sis4ResetBus;
    InitData->HwAdapterState = Sis4AdapterState;
    InitData->DeviceExtensionSize = 0x7848;
    InitData->SpecificLuExtensionSize = 8;
    InitData->SrbExtensionSize = 0x10B8;
    InitData->NumberOfAccessRanges = 6;
    InitData->MapBuffers = (BOOLEAN)2;
    InitData->NeedPhysicalAddresses = TRUE;
    InitData->TaggedQueuing = TRUE;
    InitData->AutoRequestSense = TRUE;
    InitData->MultipleRequestPerLu = TRUE;
    InitData->VendorIdLength = 4;
    InitData->VendorId = (PVOID)vendorId;
    InitData->DeviceIdLength = 4;
    InitData->DeviceId = (PVOID)DeviceId;
    InitData->HwAdapterControl = Sis4AdapterControl;
    /* Observed: one more qword at initData+0x80 (0x1d1e0, extended field). */
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    HW_INITIALIZATION_DATA initData;
    static const CHAR deviceId1[] = "1184";
    static const CHAR deviceId2[] = "1185";
    NTSTATUS status1, status2;

    Sis4BuildInitData(&initData, deviceId1);
    status1 = StorPortInitialize(DriverObject, RegistryPath, &initData, NULL);

    Sis4BuildInitData(&initData, deviceId2);
    status2 = StorPortInitialize(DriverObject, RegistryPath, &initData, NULL);

    return (status1 < status2) ? status1 : status2;
}

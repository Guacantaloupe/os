/*
 * percsas2i.c — Clean-room C reimplementation of Dell/LSI's percsas2i.sys
 *               (PERC SAS RAID storport miniport, x64, analyzed from
 *               Windows 11 24H2/25H2 shipping binary, WHQL countersigned)
 *
 * Methodology: black-box static analysis only (objdump). No vendor/Microsoft
 * source or decompiler output used. Evidence: ../../analysis/percsas2i_analysis.md
 *
 * Verified behavior contract (all from disassembly):
 *  - DriverEntry: builds a 0xD0-byte HW_INITIALIZATION_DATA (Win11 extended
 *    layout), single StorPortInitialize registration.
 *  - Callbacks: Initialize 0x1ea0, StartIo 0x40c0, Interrupt 0x7180,
 *    FindAdapter 0x1000, ResetBus 0x82f0, AdapterControl 0x1b90, plus an
 *    extended callback at initData+0x80 (0x3a20).
 *    DeviceExtensionSize 0x8A40, SrbExtensionSize 0x678, 2 access ranges,
 *    feature bytes 0x1010101, MultipleRequestPerLu TRUE, ReceiveEvent FALSE.
 *  - HwFindAdapter: reads 0x100 bytes of PCI config into a local buffer,
 *    matches vendor/device words against a 0x20-byte-entry table at
 *    0x1c000c150; *Again = FALSE.
 *  - HwStartIo: aligns SrbExtension with the mask at ext+0x21E8; one-time
 *    first-SRB hook (ext+0x8510); validation helper 0x464C; SRB_FUNCTION_POWER
 *    (0x24) drives the power path (state 4 with ext+0x188->0x28 callback);
 *    only functions passing the 0xF5 mask and != 0x0A proceed (EXECUTE_SCSI,
 *    IO_CONTROL, FLUSH), with a per-target table walk at ext+0x66E0
 *    (TargetId << 6).
 *
 * Documented gaps (marked inline): EXECUTE_SCSI submission, IO_CONTROL /
 * FLUSH / POWER bodies, interrupt body (0x7180), AdapterControl body
 * (0x1b90), extended callback 0x3a20, the PCI ID table contents.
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

#define PERC_FIND_SUCCESS     0
#define PERC_FIND_NOT_PRESENT 2

/* Observed extension offsets. */
#define PERC_EXT_ALIGN_MASK   0x21E8
#define PERC_EXT_FIRST_SRB    0x8510
#define PERC_EXT_POWER_FLAG   0x21EF
#define PERC_EXT_PWR_CB_CTX   0x188
#define PERC_EXT_PWR_ACTIVE   0x8A18
#define PERC_EXT_PWR_SRB      0x8A30
#define PERC_EXT_TARGET_TBL   0x66E0
#define PERC_EXT_QUEUE_LIMIT  0x76E0
#define PERC_EXT_POWER_BUSY   0x7BBE

/* SRB function mask observed in the dispatch (allowed: 0, 2, 8; 0x0A rejected). */
#define PERC_FN_MASK          0xF5

/* ------------------------------------------------------------------ */
/* HwFindAdapter (observed 0x1000)                                     */
/* ------------------------------------------------------------------ */

static ULONG NTAPI
PercFindAdapter(_In_ PVOID DeviceExtension,
                _In_ PVOID HwContext,
                _In_ PVOID BusInformation,
                _In_ PCHAR ArgumentString,
                _In_ PPORT_CONFIGURATION_INFORMATION ConfigInfo,
                _In_ PBOOLEAN Again)
{
    UCHAR pciConfig[0x100];

    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(HwContext);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ArgumentString);

    /* Observed: *Again = FALSE; read 0x100 bytes of PCI config. */
    *Again = FALSE;
    RtlZeroMemory(pciConfig, sizeof(pciConfig));

    if (StorPortGetBusData(DeviceExtension, 0 /* PCI Configuration */,
                           ConfigInfo->SystemIoBusNumber,
                           ConfigInfo->SlotNumber,
                           pciConfig, 0, sizeof(pciConfig)) != sizeof(pciConfig)) {
        return PERC_FIND_NOT_PRESENT;
    }

    /* Observed: vendor/device words matched against a 0x20-byte-entry table
     * at 0x1c000c150 (Dell PERC / LSI SAS IDs). GAP: table contents. */
    {
        USHORT vendor = *(PUSHORT)(pciConfig + 0);
        USHORT device = *(PUSHORT)(pciConfig + 2);
        UNREFERENCED_PARAMETER(vendor);
        UNREFERENCED_PARAMETER(device);
    }

    return PERC_FIND_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* HwInitialize (observed 0x1ea0 — body GAP)                           */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
PercInitialize(_In_ PVOID DeviceExtension)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    /* GAP: adapter initialization body not disassembled. */
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* HwStartIo (observed 0x40c0)                                         */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
PercStartIo(_In_ PVOID DeviceExtension, _In_ PSCSI_REQUEST_BLOCK Srb)
{
    PUCHAR ext = (PUCHAR)DeviceExtension;
    PUCHAR srbExt = (PUCHAR)Srb->SrbExtension;
    USHORT alignMask = *(PUSHORT)(ext + PERC_EXT_ALIGN_MASK);
    BOOLEAN result = TRUE;

    /* Observed: SrbExtension aligned with the adapter's mask. */
    srbExt = (PUCHAR)(((ULONG_PTR)srbExt + alignMask) & ~(ULONG_PTR)alignMask);

    /* Observed one-time first-SRB hook. */
    if (ext[PERC_EXT_FIRST_SRB] == 1) {
        /* GAP: 0x76c4 first-init body. */
        ext[PERC_EXT_FIRST_SRB] = 0;
    }

    /* GAP: validation helper 0x464c (rejects on FALSE). */

    if (Srb->Function == SRB_FUNCTION_POWER) {
        /* Observed power path: states 4..6 mark the power flag; type 4
         * invokes the context callback at ext->0x188->0x28 and parks the SRB. */
        if ((ULONG)Srb->SrbStatus - 4 <= 2) {
            ext[PERC_EXT_POWER_FLAG] = 1;
        }
        if (*(PULONG)((PUCHAR)Srb + 0x08) == 4) {
            PUCHAR cbCtx = *(PUCHAR *)(ext + PERC_EXT_PWR_CB_CTX);
            ext[PERC_EXT_POWER_BUSY] = 1;
            if (cbCtx != NULL && *(PVOID *)(cbCtx + 0x28) != NULL) {
                /* GAP: indirect power callback at [ctx+0x28]. */
            }
            *(PULONG)(ext + PERC_EXT_PWR_ACTIVE) = 1;
            *(PVOID *)(ext + PERC_EXT_PWR_SRB) = Srb;
            /* GAP: power processing (0x46d0). */
            return TRUE;
        }
    }

    /* Observed dispatch mask: only functions with (fn & 0xF5) == 0 pass,
     * and 0x0A is explicitly rejected. */
    if ((Srb->Function & PERC_FN_MASK) != 0 || Srb->Function == 0x0A) {
        Srb->SrbStatus = SRB_STATUS_INVALID_REQUEST;
        StorPortNotification(RequestComplete, DeviceExtension, Srb);
        return TRUE;
    }

    /* Observed: per-target walk when the SrbExtension flag is set and the
     * queue limit allows (ext+0x66E0, TargetId << 6). */
    if (srbExt[0x54D] != 0 && *(PULONG)(ext + PERC_EXT_QUEUE_LIMIT) > 1) {
        PUCHAR targetEntry = ext + PERC_EXT_TARGET_TBL + ((ULONG)Srb->TargetId << 6);
        UNREFERENCED_PARAMETER(targetEntry);
        /* GAP: per-target processing tail. */
    }

    switch (Srb->Function) {
    case SRB_FUNCTION_EXECUTE_SCSI:
        /* GAP: register-level submission not disassembled. */
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;
    case SRB_FUNCTION_IO_CONTROL:
    case SRB_FUNCTION_FLUSH:
        /* GAP: bodies not disassembled. */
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
PercInterrupt(_In_ PVOID DeviceExtension)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    /* GAP: interrupt body (0x7180) not disassembled. */
    return FALSE;
}

static BOOLEAN NTAPI
PercResetBus(_In_ PVOID DeviceExtension, _In_ ULONG PathId)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(PathId);
    /* GAP: reset body (0x82f0) not disassembled. */
    return TRUE;
}

static SCSI_ADAPTER_CONTROL_STATUS NTAPI
PercAdapterControl(_In_ PVOID DeviceExtension, _In_ SCSI_ADAPTER_CONTROL_TYPE ControlType, _In_ PVOID Parameters)
{
    UNREFERENCED_PARAMETER(DeviceExtension);
    UNREFERENCED_PARAMETER(ControlType);
    UNREFERENCED_PARAMETER(Parameters);
    /* GAP: 0x1b90 body not disassembled. */
    return ScsiAdapterControlSuccess;
}

/* ------------------------------------------------------------------ */
/* DriverEntry (observed 0xf000): single registration.                 */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    HW_INITIALIZATION_DATA initData;
    NTSTATUS status;

    RtlZeroMemory(&initData, sizeof(initData));
    initData.HwInitializationDataSize = 0xD0;
    initData.AdapterInterfaceType = PCIBus;
    initData.HwInitialize = PercInitialize;
    initData.HwStartIo = PercStartIo;
    initData.HwInterrupt = PercInterrupt;
    initData.HwFindAdapter = PercFindAdapter;
    initData.HwResetBus = PercResetBus;
    initData.DeviceExtensionSize = 0x8A40;
    initData.SrbExtensionSize = 0x678;
    initData.NumberOfAccessRanges = 2;
    initData.MapBuffers = TRUE;
    initData.NeedPhysicalAddresses = TRUE;
    initData.TaggedQueuing = TRUE;
    initData.AutoRequestSense = TRUE;
    initData.MultipleRequestPerLu = TRUE;
    initData.ReceiveEvent = FALSE;
    initData.HwAdapterControl = PercAdapterControl;

    /* Observed: one more qword at initData+0x80 (0x3a20, extended field)
     * and 0x20 at initData+0xB8 (extended Win11 field). */

    status = StorPortInitialize(DriverObject, RegistryPath, &initData, NULL);
    if (!NT_SUCCESS(status)) {
        StorPortDebugPrint(0, "percsas2i: StorPortInitialize failed %x\n", status);
    }
    return status;
}

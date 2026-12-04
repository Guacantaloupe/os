/*
 * atapi.c — Clean-room C reimplementation of Microsoft's atapi.sys
 *            ("ATAPI IDE Miniport Driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "ATAPI IDE Miniport Driver"; ONE imported DLL, and it is
 *    ataport.SYS - not ntoskrnl. The string table is the version resource only.
 * 2. That single import is the most interesting thing about this driver. Every other
 *    miniport in this project (usbuhci/usbohci under USBPORT, the StorPort
 *    controllers, netvsc under NDIS) still imports ntoskrnl for pool and kernel
 *    services. atapi imports NOTHING but ataport, which means even those services
 *    come through the port driver. It is about as close to "a block of hardware
 *    protocol code" as a kernel driver gets: ataport defines the interface and atapi
 *    fills it in, down to memory allocation.
 * 3. ATAPI is the ATA Packet Interface - the SCSI command set carried over an
 *    ATA/IDE bus, used by optical drives, tape and the old ZIP drives. The crux is
 *    that ATA is a REGISTER interface (command register, data port, status bits)
 *    while SCSI is a COMMAND BLOCK. ATAPI packs the SCSI CDB into the ATA PACKET
 *    command: issue PACKET (0xA0), write the 12- or 16-byte CDB to the data
 *    register, then read the result back by polling or interrupt.
 *    So atapi's whole job is moving SCSI commands in and ATA register traffic out.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The ATAPI command block layout.
 *  - What switches between PIO and DMA.
 *  - The status-register poll timeout.
 *  - The error code to SCSI status mapping.
 *  - The ataport callback table.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef STATUS_DEVICE_NOT_READY
#define STATUS_DEVICE_NOT_READY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define AT_POOL_TAG 0x69746161u   /* 'aati' */

/* ATA task-file registers - the register interface ATAPI rides on. */
typedef struct _AT_REGISTERS {
    UCHAR   Features;
    UCHAR   SectorCount;
    UCHAR   SectorNumber;
    UCHAR   CylinderLow;
    UCHAR   CylinderHigh;
    UCHAR   DriveHead;
    UCHAR   Command;
    UCHAR   Status;             /* read: status, write: command */
} AT_REGISTERS, *PAT_REGISTERS;

/* Status bits that decide whether the command can proceed. */
#define AT_STATUS_ERR  0x01
#define AT_STATUS_DRQ  0x08
#define AT_STATUS_DF   0x20
#define AT_STATUS_DRDY 0x40
#define AT_STATUS_BSY  0x80

#define AT_COMMAND_PACKET 0xA0
#define AT_COMMAND_IDENTIFY 0xEC

/* The two transfer modes. PIO burns CPU; DMA does not but needs setup. */
typedef enum _AT_MODE {
    AtModePio = 0,
    AtModeDma
} AT_MODE;

typedef struct _AT_DEVICE {
    ULONG       DeviceIndex;
    AT_MODE     Mode;
    UCHAR       Cdb[16];        /* the SCSI command block being carried */
    ULONG       CdbLength;
    ULONG       SpinCount;
    ULONG       Timeouts;
    ULONG       PacketsSent;
    BOOLEAN     Ready;
} AT_DEVICE, *PAT_DEVICE;

typedef struct _AT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AT_DEVICE       Devices[4];     /* a classic IDE channel has two, master/slave */
    ULONG           DeviceCount;
    ULONG           PioTransfers;
    ULONG           DmaTransfers;
    EX_RUNDOWN_REF  Rundown;
} AT_STATE, *PAT_STATE;

static AT_STATE g_At;

/* ------------------------------------------------------------------ */
/* Status decoding                                                   */
/* ------------------------------------------------------------------ */

/*
 * The poll order mirrors the hardware handshake: BSY means the device is busy and
 * NOTHING else in the register is meaningful; DRQ means data is ready to move; ERR
 * means stop and read the error register. Getting this order wrong is how drivers
 * read garbage.
 * GAP: the real spin count before declaring a timeout.
 */
static NTSTATUS
AtWaitForDrq(_Inout_ PAT_DEVICE Device, _In_ UCHAR Status)
{
    if ((Status & AT_STATUS_BSY) != 0) {
        return STATUS_DEVICE_NOT_READY;
    }
    if ((Status & AT_STATUS_ERR) != 0 || (Status & AT_STATUS_DF) != 0) {
        return STATUS_UNSUCCESSFUL;
    }
    if ((Status & AT_STATUS_DRQ) == 0) {
        return STATUS_DEVICE_NOT_READY;
    }
    Device->SpinCount++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* PACKET command                                                    */
/* ------------------------------------------------------------------ */

/*
 * Sending a SCSI command means: program the register file with the byte count and
 * the PACKET command, then push the CDB through the data port. The CDB never
 * appears in the registers - it goes through the data path.
 * GAP: the byte count computation and the interrupt handling.
 */
static NTSTATUS
AtSendPacket(_Inout_ PAT_DEVICE Device, _In_ const UCHAR *Cdb, _In_ ULONG CdbLength)
{
    AT_REGISTERS registers;

    if (Cdb == NULL || (CdbLength != 12 && CdbLength != 16)) {
        return STATUS_UNSUCCESSFUL;
    }

    RtlZeroMemory(&registers, sizeof(registers));
    registers.Features = 0;                 /* DMA once set, PIO otherwise */
    registers.SectorCount = 0;              /* the hardware byte-count limits apply */
    registers.Command = AT_COMMAND_PACKET;

    RtlCopyMemory(Device->Cdb, Cdb, CdbLength);
    Device->CdbLength = CdbLength;
    Device->PacketsSent++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Transfer                                                          */
/* ------------------------------------------------------------------ */

/*
 * PIO copies through the CPU; DMA hands the transfer to the controller. Both are
 * needed because a device may refuse one.
 */
static NTSTATUS
AtTransfer(_Inout_ PAT_STATE State, _Inout_ PAT_DEVICE Device, _In_ ULONG ByteCount)
{
    KIRQL irql;
    NTSTATUS status = STATUS_SUCCESS;

    if (!Device->Ready) {
        return STATUS_DEVICE_NOT_READY;
    }

    switch (Device->Mode) {
    case AtModePio:
        /* GAP: the rep insw/outsw loop. */
        KeAcquireSpinLock(&State->Lock, &irql);
        State->PioTransfers++;
        KeReleaseSpinLock(&State->Lock, irql);
        break;
    case AtModeDma:
        /* GAP: the PRD list setup and the DMA start. */
        KeAcquireSpinLock(&State->Lock, &irql);
        State->DmaTransfers++;
        KeReleaseSpinLock(&State->Lock, irql);
        break;
    default:
        return STATUS_UNSUCCESSFUL;
    }

    (VOID)ByteCount;
    return status;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR readCapacity[12];
    UCHAR status = AT_STATUS_DRDY;
    NTSTATUS rc;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_At, sizeof(g_At));
    KeInitializeSpinLock(&g_At.Lock);
    ExInitializeRundownProtection(&g_At.Rundown);

    /* One ATAPI device on the channel, in PIO mode. */
    g_At.Devices[0].DeviceIndex = 0;
    g_At.Devices[0].Mode = AtModePio;
    g_At.Devices[0].Ready = TRUE;
    g_At.DeviceCount = 1;

    /* READ CAPACITY is a 12-byte CDB and is the first thing any storage stack asks. */
    RtlZeroMemory(readCapacity, sizeof(readCapacity));
    readCapacity[0] = 0x25;
    (VOID)AtSendPacket(&g_At.Devices[0], readCapacity, 12);

    rc = AtWaitForDrq(&g_At.Devices[0], status);
    if (NT_SUCCESS(rc)) {
        (VOID)AtTransfer(&g_At, &g_At.Devices[0], 8);
    } else {
        g_At.Devices[0].Timeouts++;
    }

    /* ataport owns the device object and the IRP path, and it supplies the pool and
     * register access too - which is why this driver imports nothing else. The
     * callback registration is recorded rather than stubbed: ataport.h is not in
     * this header set. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AtPassThrough;
    return STATUS_SUCCESS;
}
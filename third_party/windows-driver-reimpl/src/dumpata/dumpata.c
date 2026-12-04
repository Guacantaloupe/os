/*
 * dumpata.c — Clean-room C reimplementation of Microsoft's dumpata.sys
 *              ("ATAPI Dump Driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "ATAPI Dump Driver"; two DLLs - ntoskrnl and HAL - and
 *    a string table holding nothing but the version resource plus a WMI logger path.
 * 2. This is the fourth and last piece of the ATA stack in this project:
 *      pciidex  bus: find channels, program timing registers
 *      ataport  port and protocol: queueing, timeouts, timing choice
 *      atapi    miniport: SCSI CDB into ATA registers
 *      dumpata  the CRASH DUMP driver
 *    Why a separate dump driver at all: at crash time the full stack is gone. The
 *    command queue, the timeout thread and the DPCs are not running, interrupts are
 *    unreliable, and paged memory cannot be touched - the page file may be on the
 *    very disk being written. So the dump path must be self-contained: PIO only
 *    (DMA needs an interrupt to complete), poll the status register, and write the
 *    memory image into the disk's reserved dump area.
 *    That is exactly why this driver imports only ntoskrnl and HAL: it needs the most
 *    primitive route available.
 * 3. The split with ataport is clean: the CONFIGURATION (DeviceDumpLevel,
 *    DeviceDumpMaxSize, DeviceDumpVendorGPLogAddress) lives there and is read before
 *    the crash; the ACTUAL WRITING lives here and only has to execute.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - How the dump area is located (partition table? registry?).
 *  - The PIO transfer implementation.
 *  - The timeout and give-up policy.
 *  - The interface to dumpstor / crashdmp.
 *  - Device selection when there are several.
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

#define DU_POOL_TAG 0x74617564u   /* 'duat' */
#define DU_MAX_RETRIES 3

/* ATA status bits, as atapi uses them but polled here with no interrupt at all. */
#define DU_STATUS_ERR  0x01
#define DU_STATUS_DRQ  0x08
#define DU_STATUS_DF   0x20
#define DU_STATUS_DRDY 0x40
#define DU_STATUS_BSY  0x80

#define DU_SECTOR_SIZE 512

/* The dump area: a reserved span of sectors that is not part of any file system. */
typedef struct _DU_TARGET {
    ULONG   FirstSector;            /* GAP: how this is discovered */
    ULONG   SectorCount;
    ULONG   Cursor;                 /* where the next write goes */
    BOOLEAN Valid;
    BOOLEAN PioOnly;
} DU_TARGET, *PDU_TARGET;

typedef struct _DU_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    DU_TARGET       Target;
    ULONG64         BytesWritten;
    ULONG           PollTimeouts;
    ULONG           WriteFailures;
    ULONG           RetriesUsed;
    BOOLEAN         DumpInProgress;
    EX_RUNDOWN_REF  Rundown;
} DU_STATE, *PDU_STATE;

static DU_STATE g_Du;

/* ------------------------------------------------------------------ */
/* Polling completion                                                */
/* ------------------------------------------------------------------ */

/*
 * With no interrupt available, completion is detected by polling. The order matters
 * and is the same as atapi's: BSY first, because while BSY is set nothing else in
 * the register means anything.
 * GAP: the real spin budget before giving up.
 */
static NTSTATUS
DuPollComplete(_In_ ULONG Status)
{
    if ((Status & DU_STATUS_BSY) != 0) {
        return STATUS_DEVICE_NOT_READY;
    }
    if ((Status & DU_STATUS_ERR) != 0 || (Status & DU_STATUS_DF) != 0) {
        return STATUS_UNSUCCESSFUL;
    }
    if ((Status & DU_STATUS_DRQ) == 0) {
        return STATUS_DEVICE_NOT_READY;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dump write                                                        */
/* ------------------------------------------------------------------ */

/*
 * A dump write is synchronous, single-command, PIO. No queue, no retry storm: if the
 * disk will not take the data, the dump is lost, and burning cycles retrying inside a
 * crashing kernel is worse than losing it.
 */
static NTSTATUS
DuWriteSectors(_Inout_ PDU_STATE State, _In_ const UCHAR *Data, _In_ ULONG SectorCount)
{
    ULONG i;
    NTSTATUS status = STATUS_SUCCESS;

    if (Data == NULL || SectorCount == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    if (!State->Target.Valid || !State->Target.PioOnly) {
        return STATUS_UNSUCCESSFUL;
    }
    if (State->Target.Cursor + SectorCount > State->Target.SectorCount) {
        return STATUS_UNSUCCESSFUL;     /* the reserved area is full */
    }

    for (i = 0; i < SectorCount; i++) {
        ULONG attempt = 0;
        BOOLEAN written = FALSE;

        while (attempt < DU_MAX_RETRIES && !written) {
            /* GAP: the actual rep outsw of one sector. */
            UCHAR status = DU_STATUS_DRDY | DU_STATUS_DRQ;

            if (NT_SUCCESS(DuPollComplete(status))) {
                written = TRUE;
            } else {
                State->PollTimeouts++;
                attempt++;
                State->RetriesUsed++;
            }
        }

        if (!written) {
            State->WriteFailures++;
            return STATUS_IO_TIMEOUT;   /* give up rather than loop forever */
        }
        State->Target.Cursor++;
        State->BytesWritten += DU_SECTOR_SIZE;
    }

    return status;
}

/* ------------------------------------------------------------------ */
/* Image walk                                                        */
/* ------------------------------------------------------------------ */

/*
 * The image is written from PHYSICAL memory: paged memory cannot be touched because
 * the page file may be the device being written to. What is dumped is therefore a
 * physical range walk, not a virtual one.
 * GAP: which physical ranges are included and in what order.
 */
static NTSTATUS
DuDumpRange(_Inout_ PDU_STATE State, _In_ const UCHAR *PhysicalData, _In_ ULONG Length)
{
    ULONG sectors;

    if (PhysicalData == NULL || Length == 0) {
        return STATUS_UNSUCCESSFUL;
    }

    sectors = (Length + DU_SECTOR_SIZE - 1) / DU_SECTOR_SIZE;
    return DuWriteSectors(State, PhysicalData, sectors);
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
DuPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR page[DU_SECTOR_SIZE];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Du, sizeof(g_Du));
    KeInitializeSpinLock(&g_Du.Lock);
    ExInitializeRundownProtection(&g_Du.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Du.Self = deviceObject;

    /* A reserved dump area and a single PIO sector write, which is the whole job. */
    g_Du.Target.FirstSector = 0;
    g_Du.Target.SectorCount = 1024;
    g_Du.Target.Cursor = 0;
    g_Du.Target.Valid = TRUE;
    g_Du.Target.PioOnly = TRUE;

    RtlZeroMemory(page, sizeof(page));
    (VOID)DuDumpRange(&g_Du, page, sizeof(page));

    /* The configuration (level, maximum size, GP log address) is read by ataport
     * before the crash; nothing here consults it, because by the time this code runs
     * the registry may not be reachable. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = DuPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DuPassThrough;
    return STATUS_SUCCESS;
}
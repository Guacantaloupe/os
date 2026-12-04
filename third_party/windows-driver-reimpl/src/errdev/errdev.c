/*
 * errdev.c — Clean-room C reimplementation of Microsoft's errdev.sys
 *            ("Error Device Driver", x64, analyzed from Windows 11 build
 *             10.0.26100.1150 — VERSIONINFO FileVersion 10.0.26100.1150).
 *
 * Methodology: black-box static analysis only (objdump -x/-d/-s). No Microsoft
 * source or decompiler output used. Evidence: ../../analysis/errdev_analysis.md
 *
 * What the driver is: the WHEA-facing "error device" driver. It is a KMDF
 * function driver for a firmware-described error device that owns two shared
 * error pages. It does four things:
 *
 *  1. DriverEntry registers two WHEA error sources (source types 8 and 0xd —
 *     observed immediates 0x8 / 0xd at 0x90eb / 0x9103) with a callback pair
 *     each, and initialises two protected lists plus one work item.
 *  2. AddDevice creates the FDO, publishes the device interface
 *     {f5db5311-ba24-4a6c-970f-95bf4fa49424} (.rdata 0x4160), creates an I/O
 *     queue whose device-control handler completes every request with
 *     STATUS_INVALID_DEVICE_REQUEST (0x85e0), and queries the ACPI bus for
 *     GUID_ACPI_INTERFACE_STANDARD {b091a08a-ba97-11d0-bd14-00aa00b7b32a}
 *     (.rdata 0x4170) at 0x58 bytes / version 1 (0x81a2-0x81b0).
 *  3. When the ACPI interface signals notify code 0x80 (0x1031) and the
 *     "armed" flag is 1 (0x1029), the first arrival wins a refcount gate
 *     (lock xadd at 0x103b) and queues the work item at CriticalWorkQueue.
 *  4. The worker (0x8290 / 0x1070) walks both lists under the push lock. Per
 *     node it maps the firmware error page with MmMapIoSpaceEx(...,
 *     PAGE_READWRITE|PAGE_NOCACHE = 0x204), checks the page's status dword
 *     (-1 means "nothing pending"), and on status bit 1 builds a
 *     WHEA_ERROR_PACKET_V2 ('WHEA', version 3, ErrorSourceType 8, notify-type
 *     GUID {3e62a467-ab40-409a-a698-f362d464b38f}) and reports it with
 *     PshedRetrieveErrorInfo + WheaReportHwError.
 *
 * The original is KMDF; every observable behavior is reproduced here in plain
 * WDM idiom:
 *  - FDO + IoRegisterDeviceInterface for {f5db5311-...}.
 *  - IRP_MN_QUERY_INTERFACE towards the PDO for GUID_ACPI_INTERFACE_STANDARD
 *    (the WDM form of WdfFdoQueryForInterface), kept in the extension.
 *  - IRP_MJ_DEVICE_CONTROL always completes with STATUS_INVALID_DEVICE_REQUEST,
 *    exactly like EvtIoDeviceControl at 0x85e0.
 *  - A critical work item, two push-lock-protected lists, and the same
 *    "first caller only" arming gate.
 *
 * Documented gaps (marked inline): the ACPI interface slot used to register the
 * notify routine (interface +0x48, the 7th pointer of the 0x58-byte table) has
 * no WDM-documented name; the exact WHEA_ERROR_SOURCE_CONFIGURATION layout is
 * not in the public headers, so only the two observed callback slots and the
 * observed zero fields are reproduced; the worker's per-branch bookkeeping for
 * the second list (0x14ec / 0x1a68) is not recovered.
 *
 * KMDF/FxStub, WPP and CRT boilerplate are omitted per project methodology.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NO_MEMORY
#define STATUS_NO_MEMORY ((NTSTATUS)0xC0000017L)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Push locks: the original imports the "Ex" flavours with a flags argument
 * (hints 0x153 / 0x891), and the ReactOS-derived DDK headers have neither. */
typedef ULONG_PTR EX_PUSH_LOCK, *PEX_PUSH_LOCK;
NTKERNELAPI VOID NTAPI ExInitializePushLock(PEX_PUSH_LOCK);
NTKERNELAPI VOID NTAPI ExAcquirePushLockExclusiveEx(PEX_PUSH_LOCK, ULONG);
NTKERNELAPI VOID NTAPI ExReleasePushLockExclusiveEx(PEX_PUSH_LOCK, ULONG);

/* MmMapIoSpaceEx (hint 0x61e) — not in the DDK headers either. */
NTKERNELAPI PVOID NTAPI MmMapIoSpaceEx(PHYSICAL_ADDRESS PhysicalAddress,
                                       SIZE_T NumberOfBytes,
                                       ULONG Protect);

/* WHEA / PSHED entry points. The public headers do not describe the
 * error-source configuration block, so the two observed callback slots are
 * modelled structurally (see ED_ERROR_SOURCE_CONFIG). */
NTKERNELAPI NTSTATUS NTAPI WheaConfigureErrorSource(ULONG SourceType, PVOID Configuration);
NTKERNELAPI NTSTATUS NTAPI WheaReportHwError(PVOID ErrorPacket);
NTKERNELAPI NTSTATUS NTAPI PshedRetrieveErrorInfo(PVOID Context, PVOID Buffer);

#define ED_POOL_TAG        0x76447245u   /* 'ErDv' — observed allocation tag */
#define ED_PAGE_PROTECT    0x00000204u   /* PAGE_READWRITE | PAGE_NOCACHE */
#define ED_ACPI_NOTIFY     0x80u         /* observed notify code (0x1031) */

/* WHEA error source types registered by DriverEntry (observed immediates). */
#define ED_WHEA_SOURCE_A   0x08u
#define ED_WHEA_SOURCE_B   0x0du

/* WHEA error packet constants (0x851c-0x8576). */
#define ED_WHEA_SIGNATURE  0x41454857u   /* 'WHEA' */
#define ED_WHEA_VERSION    3u
#define ED_WHEA_TYPE       6u
#define ED_WHEA_HDR_SIZE   0x50u         /* observed at packet +0x40 */
#define ED_WHEA_TAIL       7u            /* observed at packet +0x38 */
#define ED_PAGE_NO_ERROR   0xffffffffu   /* page status == -1 -> idle */

/* Device interface GUID (bytes at .rdata 0x4160):
 * {f5db5311-ba24-4a6c-970f-95bf4fa49424}. */
static const GUID EdDeviceInterfaceGuid =
    { 0xf5db5311, 0xba24, 0x4a6c, { 0x97, 0x0f, 0x95, 0xbf, 0x4f, 0xa4, 0x94, 0x24 } };

/* GUID_ACPI_INTERFACE_STANDARD (bytes at .rdata 0x4170). */
static const GUID EdAcpiInterfaceGuid =
    { 0xb091a08a, 0xba97, 0x11d0, { 0xbd, 0x14, 0x00, 0xaa, 0x00, 0xb7, 0xb3, 0x2a } };

/* WHEA notify-type GUID put in every reported packet (.rdata 0x4180):
 * {3e62a467-ab40-409a-a698-f362d464b38f}. */
static const GUID EdNotifyTypeGuid =
    { 0x3e62a467, 0xab40, 0x409a, { 0xa6, 0x98, 0xf3, 0x62, 0xd4, 0x64, 0xb3, 0x8f } };

/* ------------------------------------------------------------------ */
/* Wire structures                                                     */
/* ------------------------------------------------------------------ */

/* WHEA_ERROR_PACKET_V2 header as written at 0x851c-0x8576. Field names for
 * the tail half are inferred from the offsets only. */
typedef struct _ED_WHEA_PACKET {
    ULONG   Signature;        /* +0x00  'WHEA' */
    ULONG   Version;          /* +0x04  3 */
    ULONG   Length;           /* +0x08  total buffer size */
    ULONG   Flags;            /* +0x0c  0 */
    ULONG   ErrorType;        /* +0x10  6 */
    ULONG   ErrorSeverity;    /* +0x14  copied from the page (+0x10) */
    ULONG   ErrorSourceId;    /* +0x18  copied from the node (+0x5c) */
    ULONG   ErrorSourceType;  /* +0x1c  8 */
    GUID    NotifyType;       /* +0x20  {3e62a467-...} */
    ULONG   Reserved30[2];    /* +0x30 */
    ULONG   Tail;             /* +0x38  7 */
    ULONG   Reserved3c;       /* +0x3c */
    ULONG   RawDataOffset;    /* +0x40  0x50 */
    ULONG   RawDataLength;    /* +0x44  capped against the page lengths */
    UCHAR   RawData[1];       /* +0x48  (the copy at 0x2240) */
} ED_WHEA_PACKET, *PED_WHEA_PACKET;

/* One node per error record (0x84d0 / 0x15f4 / 0x17e0 build these). Only the
 * offsets the worker actually dereferences are reproduced. */
typedef struct _ED_RECORD {
    LIST_ENTRY  Link;         /* +0x00 */
    PVOID       Packet;       /* +0x18  WHEA packet buffer, also the PSHED
                               *        context handed to PshedRetrieveErrorInfo */
    ULONG       PacketSize;   /* +0x20  size handed to ExAllocatePool2 */
    PVOID       PageInfo;     /* +0x28  pointer to {PHYSICAL_ADDRESS, ...} */
    ULONG       PageSize;     /* +0x30 */
    PVOID       PageBase;     /* +0x38  MmMapIoSpaceEx result */
    UCHAR       Context[0x18];/* +0x40  PSHED retrieval output */
    ULONG       SourceId;     /* +0x5c  copied into the packet */
    PVOID       Buffer;       /* +0x78  second-list staging buffer */
} ED_RECORD, *PED_RECORD;

/* One of the two protected lists (globals 0x5440 / 0x5450). */
typedef struct _ED_LIST {
    LIST_ENTRY     Head;
    EX_PUSH_LOCK   Lock;
} ED_LIST, *PED_LIST;

/* WHEA error source configuration: a 0x38-byte blob whose callback slots sit at
 * +0x08 and +0x10 (.data 0x5000 has 0x12d0/0x12f0, .data 0x5038 has
 * 0x12d0/0x13f0); every other field is zero in the image. The public headers
 * do not define this layout — GAP. */
typedef struct _ED_ERROR_SOURCE_CONFIG {
    ULONG   Zero00;           /* +0x00 */
    ULONG   Zero04;           /* +0x04 */
    PVOID   GetMaxDataSize;   /* +0x08  observed 0x12d0 */
    PVOID   Notify;           /* +0x10  observed 0x12f0 / 0x13f0 */
    ULONG   Zero18[8];        /* +0x18 .. +0x37 */
} ED_ERROR_SOURCE_CONFIG, *PED_ERROR_SOURCE_CONFIG;

typedef char ED_CONFIG_SIZE_CHECK[(sizeof(ED_ERROR_SOURCE_CONFIG) == 0x38) ? 1 : -1];

/* The 0x58-byte ACPI interface table the bus hands back (0x81a2). Only the
 * generic INTERFACE prologue and the notify-registration slot are used. */
typedef struct _ED_ACPI_INTERFACE {
    USHORT                      Size;          /* +0x00 */
    USHORT                      Version;       /* +0x02 */
    PVOID                       Context;       /* +0x08 */
    PINTERFACE_REFERENCE        InterfaceReference;   /* +0x10 */
    PINTERFACE_DEREFERENCE      InterfaceDereference; /* +0x18 */
    PVOID                       Slots[8];      /* +0x20 .. +0x57 */
} ED_ACPI_INTERFACE, *PED_ACPI_INTERFACE;

#define ED_ACPI_SLOT_REGISTER_NOTIFY 5   /* interface +0x48 (0x81da) — GAP name */

/* The notify-registration slot as called at 0x81b9-0x81e0:
 *   status = slot(handle, callback, context)
 * with callback = 0x1020 (EdAcpiNotify) and context = the WDFDEVICE. */
typedef NTSTATUS (NTAPI *PED_REGISTER_NOTIFY)(PVOID Handle,
                                              VOID (NTAPI *Callback)(PVOID, ULONG),
                                              PVOID Context);

typedef struct _ED_EXTENSION {
    PDEVICE_OBJECT      Self;
    PDEVICE_OBJECT      LowerDevice;
    UNICODE_STRING      InterfaceName;
    ED_ACPI_INTERFACE   AcpiInterface;     /* 0x58 bytes (ctx+0x10 in原) */
    PVOID               AcpiHandle;        /* ctx+0x68 */
    BOOLEAN             NotifyRegistered;
} ED_EXTENSION, *PED_EXTENSION;

/* ------------------------------------------------------------------ */
/* Global state (globals at 0x5428..0x5458)                            */
/* ------------------------------------------------------------------ */

static ED_LIST  g_ListA;          /* 0x5450 — source type 8 records */
static ED_LIST  g_ListB;          /* 0x5440 — source type 0xd records */
static LONG     g_ArmCount;       /* 0x5428 — "first arrival" gate */
static LONG     g_Armed;          /* 0x5430 — 1 once the work item is armed */
static WORK_QUEUE_ITEM g_WorkItem;/* 0x5408 */
static ED_EXTENSION *g_LastExtension;  /* 0x5400 — work item context */

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
EdComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Free one record: unmap the page, drop the WHEA packet and the node itself
 * (0x1070's drain loop; the original frees with the same 'ErDv' tag). */
static VOID
EdFreeRecord(_In_ PED_RECORD Record)
{
    if (Record->PageBase != NULL) {
        MmUnmapIoSpace(Record->PageBase, Record->PageSize);
        Record->PageBase = NULL;
    }
    if (Record->Packet != NULL) {
        ExFreePoolWithTag(Record->Packet, ED_POOL_TAG);
        Record->Packet = NULL;
    }    if (Record->Buffer != NULL) {
        ExFreePoolWithTag(Record->Buffer, ED_POOL_TAG);
        Record->Buffer = NULL;
    }
    ExFreePoolWithTag(Record, ED_POOL_TAG);
}

/* Drain a list under its push lock, freeing every node. */
static VOID
EdDrainList(_Inout_ PED_LIST List)
{
    LIST_ENTRY *entry;

    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&List->Lock, 0);

    while (!IsListEmpty(&List->Head)) {
        entry = RemoveHeadList(&List->Head);
        EdFreeRecord(CONTAINING_RECORD(entry, ED_RECORD, Link));
    }

    ExReleasePushLockExclusiveEx(&List->Lock, 0);
    KeLeaveCriticalRegion();
}

/* Append a record to the tail of a list (0x1368-0x1387 / the mirrored block in
 * 0x13f0). */
static VOID
EdEnqueue(_Inout_ PED_LIST List, _In_ PED_RECORD Record)
{
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusiveEx(&List->Lock, 0);
    InsertTailList(&List->Head, &Record->Link);
    ExReleasePushLockExclusiveEx(&List->Lock, 0);
    KeLeaveCriticalRegion();
}

/* ------------------------------------------------------------------ */
/* Worker (0x8290 and the tail of 0x1070)                              */
/* ------------------------------------------------------------------ */

/*
 * Report one firmware error record (0x84d0 + the PSHED/WHEA pair at
 * 0x8339-0x835d):
 *   page = mapped page
 *   if (page->Status & 2)                        // error pending
 *       build the WHEA packet, PshedRetrieveErrorInfo(node->Packet, node+0x40),
 *       WheaReportHwError(packet)
 *   page->Status &= ~2
 *   if (page->Status & 1) page->Status &= ~1      // 0x836f-0x8376
 */
static NTSTATUS
EdReportRecord(_In_ PED_RECORD Record)
{
    PED_WHEA_PACKET packet;
    PULONG status;
    ULONG rawLength;
    NTSTATUS result;

    if (Record->PageBase == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    status = (PULONG)Record->PageBase;
    if (*(PULONG64)Record->PageBase == 0xffffffffffffffffULL) {
        return STATUS_UNSUCCESSFUL;          /* observed `cmpq $-1,(%rcx)` */
    }

    if ((*status & 0x2) == 0) {
        /* Nothing to report; only the "acknowledged" bit can be cleared. */
        if (*status & 0x1) {
            *status &= ~0x1u;
        }
        return STATUS_SUCCESS;
    }

    if (Record->Packet == NULL) {
        /* Lazy packet allocation (0x84ee): non-paged, 'ErDv', PktSize. */
        packet = (PED_WHEA_PACKET)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                  Record->PacketSize,
                                                  ED_POOL_TAG);
        if (packet == NULL) {
            return STATUS_NO_MEMORY;         /* observed 0xc0000017 */
        }
        RtlZeroMemory(packet, Record->PacketSize);
        Record->Packet = packet;
    }

    packet = (PED_WHEA_PACKET)Record->Packet;
    if (packet->Signature != ED_WHEA_SIGNATURE) {
        packet->Signature = ED_WHEA_SIGNATURE;
        packet->Version = ED_WHEA_VERSION;
        packet->Length = Record->PacketSize;
        packet->Flags = 0;
        packet->ErrorType = ED_WHEA_TYPE;
        packet->ErrorSourceType = ED_WHEA_SOURCE_A;
        packet->NotifyType = EdNotifyTypeGuid;
        packet->Tail = ED_WHEA_TAIL;
        packet->RawDataOffset = ED_WHEA_HDR_SIZE;
    }

    /* Severity and source id come from the page / node (0x85a9 / 0x8546). */
    packet->ErrorSeverity = *(PULONG)((PUCHAR)Record->PageBase + 0x10);
    packet->ErrorSourceId = Record->SourceId;

    /* Raw data length: 0x14 (page header) + two page lengths, capped by the
     * node's page size (0x8587-0x85b0). */
    rawLength = 0x14 +
                *(PULONG)((PUCHAR)Record->PageBase + 0x08) +
                *(PULONG)((PUCHAR)Record->PageBase + 0x0c);
    if (rawLength > Record->PageSize) {
        rawLength = Record->PageSize;
    }
    packet->RawDataLength = rawLength;

    /* The raw payload starts right after the 0x50-byte header (0x2240). */
    RtlCopyMemory(packet->RawData, (PUCHAR)Record->PageBase + 0x14,
                  (rawLength > 0x14) ? (rawLength - 0x14) : 0);

    result = PshedRetrieveErrorInfo(Record->Packet,
                                    (PUCHAR)Record + 0x40);
    if (!NT_SUCCESS(result)) {
        return result;
    }
    result = WheaReportHwError(packet);
    *status &= ~0x2u;                        /* observed `andl $~2,(%rsi)` */
    return result;
}

/*
 * The work item body (0x8290). Each of the two lists is walked under its own
 * push lock: every record is lazily mapped and reported, then the loop re-runs
 * while the reference count stays positive (observed `lock xadd`/`jg` pair at
 * 0x8363 and 0x849f). The reference bookkeeping of the original is not
 * recovered (GAP); one scan per list is performed here.
 */
static VOID NTAPI
EdWorker(_In_ PVOID Context)
{
    PED_LIST lists[2];
    ULONG pass;

    lists[0] = &g_ListA;
    lists[1] = &g_ListB;

    for (pass = 0; pass < 2; pass++) {
        PED_LIST list = lists[pass];
        LIST_ENTRY *entry;

        KeEnterCriticalRegion();
        ExAcquirePushLockExclusiveEx(&list->Lock, 0);

        for (entry = list->Head.Flink; entry != &list->Head; entry = entry->Flink) {
            PED_RECORD record = CONTAINING_RECORD(entry, ED_RECORD, Link);

            if (record->PageBase == NULL && record->PageInfo != NULL) {
                /* Lazy mapping (0x8300): the PA is the qword in the page-info
                 * block, the length is node+0x30. */
                PHYSICAL_ADDRESS pa;

                pa.QuadPart = (LONGLONG)*(PULONG64)record->PageInfo;
                record->PageBase = MmMapIoSpaceEx(pa, record->PageSize,
                                                  ED_PAGE_PROTECT);
                if (record->PageBase == NULL) {
                    continue;
                }
            }
            EdReportRecord(record);
        }

        ExReleasePushLockExclusiveEx(&list->Lock, 0);
        KeLeaveCriticalRegion();
    }

    UNREFERENCED_PARAMETER(Context);
}

/* ------------------------------------------------------------------ */
/* WHEA error-source callbacks                                         */
/* ------------------------------------------------------------------ */

/* 0x12d0: size query callback — writes
 * (ctx->[0x10] + 0x50 + ctx->[0x2c]) and bumps ctx->[0x18]. */
static NTSTATUS NTAPI
EdSourceGetSize(_In_ PVOID Context, _Out_ PULONG Size)
{
    PUCHAR ctx = (PUCHAR)Context;

    *Size = *(PULONG)(ctx + 0x10) + ED_WHEA_HDR_SIZE + *(PULONG)(ctx + 0x2c);
    (*(PULONG)(ctx + 0x18))++;
    return STATUS_SUCCESS;
}

/*
 * 0x12f0 / 0x13f0: the per-source notification callbacks. Contract, observed:
 *   packet->Context (+0x40) must be 3, else STATUS_NOT_SUPPORTED
 *   if (!arg1) return STATUS_SUCCESS                    (early out)
 *   build a record for this list; enqueue it
 *   if (g_Armed == 0) { g_ArmCount = 0; arm the work item; g_Armed = 1 }
 * The record builders (0x15f4 / 0x17e0) are not recovered — GAP.
 */
static NTSTATUS NTAPI
EdSourceNotify(_In_ PED_LIST List, _In_ ULONG Arg1, _In_ PVOID Packet)
{
    PED_RECORD record;
    NTSTATUS status = STATUS_SUCCESS;

    if (*(PUCHAR)((PUCHAR)Packet + 0x40) != 3) {
        return STATUS_NOT_SUPPORTED;         /* observed 0xc00000bb */
    }
    if (Arg1 == 0) {
        return STATUS_SUCCESS;
    }

    /* GAP: the original derives the physical page, the packet size and the
     * source id from the error packet inside 0x15f4 / 0x17e0. Only the node
     * shape and the enqueue/arming order are reproduced. */
    record = (PED_RECORD)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ED_RECORD),
                                         ED_POOL_TAG);
    if (record == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(record, sizeof(*record));
    EdEnqueue(List, record);

    if (InterlockedCompareExchange(&g_Armed, 0, 0) == 0) {
        g_ArmCount = 0;
        g_WorkItem.WorkerRoutine = EdWorker;      /* 0x5418 */
        g_WorkItem.Parameter = g_LastExtension;   /* 0x5420 */
        InterlockedExchange(&g_Armed, 1);         /* 0x5430 */
    }

    return status;
}

static NTSTATUS NTAPI
EdSourceNotifyA(_In_ ULONG Arg1, _In_ PVOID Packet)
{
    return EdSourceNotify(&g_ListA, Arg1, Packet);
}

static NTSTATUS NTAPI
EdSourceNotifyB(_In_ ULONG Arg1, _In_ PVOID Packet)
{
    return EdSourceNotify(&g_ListB, Arg1, Packet);
}

/* ------------------------------------------------------------------ */
/* ACPI notify callback (0x1020)                                       */
/* ------------------------------------------------------------------ */

/*
 * The bus calls this for ACPI notifications. Observed contract:
 *   if (g_Armed != 1) return;
 *   if (notify code != 0x80) return;
 *   if (InterlockedIncrement(&g_ArmCount) != 1) return;  // first arrival only
 *   ExQueueWorkItem(&g_WorkItem, CriticalWorkQueue);
 */
static VOID NTAPI
EdAcpiNotify(_In_ PVOID Context, _In_ ULONG NotifyCode)
{
    UNREFERENCED_PARAMETER(Context);

    if (InterlockedCompareExchange(&g_Armed, 0, 0) != 1) {
        return;
    }
    if (NotifyCode != ED_ACPI_NOTIFY) {
        return;
    }
    if (InterlockedIncrement(&g_ArmCount) != 1) {
        return;
    }
    ExQueueWorkItem(&g_WorkItem, CriticalWorkQueue);
}

/* ------------------------------------------------------------------ */
/* Device / interface plumbing                                         */
/* ------------------------------------------------------------------ */

/* Completion for the interface query: signal and keep ownership of the IRP so
 * the caller can free it. */
static NTSTATUS NTAPI
EdQueryInterfaceComplete(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp,
                         _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Send IRP_MN_QUERY_INTERFACE to our PDO — the WDM form of
 * WdfFdoQueryForInterface at 0x81a9. */
static NTSTATUS
EdQueryAcpiInterface(_In_ PDEVICE_OBJECT Pdo, _In_ const GUID *InterfaceType,
                     _In_ USHORT Size, _In_ USHORT Version, _Out_ PVOID Interface)
{
    KEVENT event;
    PIRP irp;
    PIO_STACK_LOCATION stack;
    NTSTATUS status;

    KeInitializeEvent(&event, NotificationEvent, FALSE);

    irp = IoAllocateIrp(Pdo->StackSize, FALSE);
    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    irp->IoStatus.Information = 0;
    stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_PNP;
    stack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    stack->Parameters.QueryInterface.InterfaceType = InterfaceType;
    stack->Parameters.QueryInterface.Size = Size;
    stack->Parameters.QueryInterface.Version = Version;
    stack->Parameters.QueryInterface.Interface = (PINTERFACE)Interface;
    stack->Parameters.QueryInterface.InterfaceSpecificData = NULL;

    IoSetCompletionRoutine(irp, EdQueryInterfaceComplete, &event, TRUE, TRUE, TRUE);
    status = IoCallDriver(Pdo, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
    }
    status = irp->IoStatus.Status;
    /* The completion routine returned STATUS_MORE_PROCESSING_REQUIRED. */
    IoFreeIrp(irp);
    return status;
}

/* EvtIoDeviceControl (0x85e0): every control request is rejected. */
static NTSTATUS NTAPI
EdDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return EdComplete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

static NTSTATUS NTAPI
EdCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return EdComplete(Irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI
EdPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PED_EXTENSION ext = (PED_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        EdDrainList(&g_ListA);
        EdDrainList(&g_ListB);
        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        RtlFreeUnicodeString(&ext->InterfaceName);
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

/*
 * EvtDriverDeviceAdd (0x8010), in order:
 *   1. create the device (attributes: size 0x38, sync scope 1, execution 1)
 *   2. publish the device interface {f5db5311-...}          (slot 0x268)
 *   3. create the I/O queue whose control handler is 0x85e0 (slot 0x4c0)
 *   4. take the driver's device object for the notify call   (slot 0x108)
 *   5. query GUID_ACPI_INTERFACE_STANDARD, 0x58 bytes, v1    (slot 0x418)
 *   6. InterfaceReference(Context)
 *   7. register EdAcpiNotify through interface +0x48         (GAP name)
 */
static NTSTATUS NTAPI
EdAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT device = NULL;
    PED_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(ED_EXTENSION), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PED_EXTENSION)device->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self = device;

    ext->LowerDevice = IoAttachDeviceToDeviceStack(device, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(device);
        return STATUS_UNSUCCESSFUL;
    }

    status = IoRegisterDeviceInterface(PhysicalDeviceObject, &EdDeviceInterfaceGuid,
                                       NULL, &ext->InterfaceName);
    if (!NT_SUCCESS(status)) {
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(device);
        return status;
    }
    IoSetDeviceInterfaceState(&ext->InterfaceName, TRUE);

    status = EdQueryAcpiInterface(PhysicalDeviceObject, &EdAcpiInterfaceGuid,
                                  sizeof(ED_ACPI_INTERFACE), 1, &ext->AcpiInterface);
    if (!NT_SUCCESS(status)) {
        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        RtlFreeUnicodeString(&ext->InterfaceName);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(device);
        return status;
    }

    /* InterfaceReference(Context) — 0x80e3 before the notify registration. */
    if (ext->AcpiInterface.InterfaceReference != NULL &&
        ext->AcpiInterface.Context != NULL) {
        ext->AcpiInterface.InterfaceReference(ext->AcpiInterface.Context);
    }

    ext->AcpiHandle = device;
    ext->NotifyRegistered = FALSE;
    g_LastExtension = ext;

    /* GAP: interface +0x48 is the notify-registration slot (0x81da hands it
     * (handle, EdAcpiNotify, device)). Its WDM name is undocumented; the call
     * shape is reproduced as observed. */
    if (ext->AcpiInterface.Slots[ED_ACPI_SLOT_REGISTER_NOTIFY] != NULL) {
        PED_REGISTER_NOTIFY registerNotify =
            (PED_REGISTER_NOTIFY)ext->AcpiInterface.Slots[ED_ACPI_SLOT_REGISTER_NOTIFY];

        status = registerNotify(ext->AcpiHandle, EdAcpiNotify, device);
        if (!NT_SUCCESS(status)) {
            /* Observed 0x81e7-0x81e0: dereference the interface, clear the
             * handle fields, return the failure. */
            if (ext->AcpiInterface.InterfaceDereference != NULL &&
                ext->AcpiInterface.Context != NULL) {
                ext->AcpiInterface.InterfaceDereference(ext->AcpiInterface.Context);
            }
            ext->AcpiHandle = NULL;
            g_LastExtension = NULL;
            return status;
        }
        ext->NotifyRegistered = TRUE;
    }

    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI
EdUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);

    EdDrainList(&g_ListA);
    EdDrainList(&g_ListB);
    InterlockedExchange(&g_Armed, 0);
    InterlockedExchange(&g_ArmCount, 0);
}

/* ------------------------------------------------------------------ */
/* DriverEntry (0x903c)                                                */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    /* .data 0x5000 / 0x5038: two 0x38-byte configuration blobs that differ only
     * in the notify callback slot. Only the observed fields are reproduced. */
    static ED_ERROR_SOURCE_CONFIG sourceConfigA;
    static ED_ERROR_SOURCE_CONFIG sourceConfigB;

    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->DriverUnload = EdUnload;
    DriverObject->DriverExtension->AddDevice = EdAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = EdCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = EdCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = EdCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = EdDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = EdPnpDispatch;

    InitializeListHead(&g_ListA.Head);
    InitializeListHead(&g_ListB.Head);
    ExInitializePushLock(&g_ListA.Lock);
    ExInitializePushLock(&g_ListB.Lock);
    g_ArmCount = 0;
    g_Armed = 0;

    RtlZeroMemory(&sourceConfigA, sizeof(sourceConfigA));
    sourceConfigA.GetMaxDataSize = (PVOID)&EdSourceGetSize;
    sourceConfigA.Notify = (PVOID)&EdSourceNotifyA;

    RtlZeroMemory(&sourceConfigB, sizeof(sourceConfigB));
    sourceConfigB.GetMaxDataSize = (PVOID)&EdSourceGetSize;
    sourceConfigB.Notify = (PVOID)&EdSourceNotifyB;

    /* Observed failures are ignored: the driver still completes DriverEntry. */
    (VOID)WheaConfigureErrorSource(ED_WHEA_SOURCE_A, &sourceConfigA);
    (VOID)WheaConfigureErrorSource(ED_WHEA_SOURCE_B, &sourceConfigB);

    return STATUS_SUCCESS;
}

/*
 * pnpmem.c — Clean-room C reimplementation of Microsoft's pnpmem.sys
 *            (x64, analyzed from Windows 11 24H2/25H2 shipping binary)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/pnpmem_analysis.md
 *
 * What the driver is: the PNP "memory module" function driver (ACPI memory
 * devices, hot add/remove). It attaches to memory PDOs, parses the allocated
 * CM_RESOURCE_LIST into physical address ranges, hot-adds them via
 * MmAddPhysicalMemory, and removes them again on (query-)remove. Ranges
 * overlapping the loader-reserved map make the device non-removable.
 *
 * Key observed facts (all verified in disassembly):
 *  - Extension size 0x78; layout: flags(0x00), IO_REMOVE_LOCK(0x08),
 *    LowerDevice(0x28), PowerState(0x30), DeviceState[7](0x34),
 *    RangeList(0x50), NoRemove(0x58), InterfaceName(0x60), Pdo(0x70).
 *  - Device interface {3FD0F03D-92E0-45FB-B75C-5ED8FFB01021}.
 *  - Devprop {9E298D3E-2D7D-4DDF-8477-3A07A7406A0F} pid 1 (read, BOOLEAN)
 *    gates the "always removable" fast path; pid 3 is written TRUE then.
 *  - Devprop {540B947E-408B-BC45-A8A2-6A0B894CBDA2} pid 1 (UINT32 <= 0xFF)
 *    is passed to an optional pre-add callback (NULL on current builds).
 *  - Registry: "Memory Removable" DWORD under
 *    \Registry\Machine\System\CurrentControlSet\Control\Session Manager\
 *    Memory Management; loader-reserved map under
 *    \Registry\Machine\Hardware\ResourceMap\System Resources\Loader Reserved
 *    value ".Raw".
 *  - IRP_MN_DEVICE_USAGE_NOTIFICATION with hot-added ranges present triggers
 *    KeBugCheckEx(0x4C, 0x10001, "Memory module can not be surprise removed
 *    safely\n", ...) — a deliberate bugcheck.
 *  - QUERY_STOP always fails STATUS_DEVICE_BUSY; QUERY_CAPABILITIES requires
 *    Version==1 and stores DeviceState[7].
 *  - DriverEntry issues HalQuerySystemInformation(0xB, 0x40, buf, &out)
 *    (level 0xB, semantics not publicly documented; failure only logs).
 *  - No DriverUnload: the driver cannot be unloaded.
 *
 * Deliberately omitted: Wil feature-staging/ETW boilerplate and CRT.
 */

#include <ddk/ntddk.h>

#ifndef FILE_DEVICE_MEMORY
#define FILE_DEVICE_MEMORY 0x00000022
#endif
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0x80000011L)
#endif
#ifndef STATUS_DELETE_PENDING
#define STATUS_DELETE_PENDING ((NTSTATUS)0xC0000056L)
#endif
#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif
#ifndef DEVPROP_TYPE_BOOLEAN
#define DEVPROP_TYPE_BOOLEAN 0x00000011u
#endif
#ifndef DEVPROP_TYPE_UINT32
#define DEVPROP_TYPE_UINT32 0x00000007u
#endif

#define PMEM_POOL_TAG   0x4D4D7048u   /* 'HpMM' observed */
#define PMEM_BUGCHECK   0x0000004Cu   /* KeBugCheckEx code observed */
#define PMEM_HAL_LEVEL  0x0000000Bu   /* HalQuerySystemInformation level observed */
#define PMEM_HAL_BUFLEN 0x00000040u

/* Observed GUIDs (raw bytes as stored in .rdata). */
static const GUID PmemInterfaceGuid =
    { 0x3fd0f03d, 0x92e0, 0x45fb, { 0xb7, 0x5c, 0x5e, 0xd8, 0xff, 0xb0, 0x10, 0x21 } };
static const DEVPROPKEY PmemPropHotplugCapable =   /* pid 1: read; pid 3: write TRUE */
    { { 0x9e298d3e, 0x2d7d, 0x4ddf, { 0x84, 0x77, 0x3a, 0x07, 0xa7, 0x40, 0x6a, 0x0f } }, 1 };
static const DEVPROPKEY PmemPropHotplugMarked =
    { { 0x9e298d3e, 0x2d7d, 0x4ddf, { 0x84, 0x77, 0x3a, 0x07, 0xa7, 0x40, 0x6a, 0x0f } }, 3 };
static const DEVPROPKEY PmemPropAddContext =
    { { 0x540b947e, 0x408b, 0xbc45, { 0xa8, 0xa2, 0x6a, 0x0b, 0x89, 0x4c, 0xbd, 0xa2 } }, 1 };

/* Observed strings. */
static const WCHAR PmemMemMgmtKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Session Manager\\Memory Management";
static const WCHAR PmemMemRemovableValue[] = L"Memory Removable";
static const WCHAR PmemLoaderReservedKey[] =
    L"\\Registry\\Machine\\Hardware\\ResourceMap\\System Resources\\Loader Reserved";
static const WCHAR PmemLoaderReservedValue[] = L".Raw";
static const CHAR  PmemRemoveLockTag[] =
    "Memory module can not be surprise removed safely\n";

/* Optional pre-add callback observed behind a NULL-tested global (0x40c0);
 * never set on current builds. Called as cb(BasePfn, PageCount, ContextByte). */
typedef NTSTATUS (NTAPI *PMEM_PREADD_CALLBACK)(ULONGLONG BasePfn, ULONGLONG PageCount, UCHAR Context);
static PMEM_PREADD_CALLBACK g_PreAddCallback = NULL;

static BOOLEAN g_MemoryRemovable = FALSE;   /* "Memory Removable" registry value */

/* Missing from some WDM header sets (documented by Microsoft). */
NTKERNELAPI NTSTATUS MmAddPhysicalMemory(_In_ PPHYSICAL_ADDRESS StartAddress, _Inout_ PLARGE_INTEGER NumberOfBytes);
NTKERNELAPI NTSTATUS MmRemovePhysicalMemory(_In_ PPHYSICAL_ADDRESS StartAddress, _Inout_ PLARGE_INTEGER NumberOfBytes);
NTKERNELAPI NTSTATUS ZwOpenKey(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
NTKERNELAPI NTSTATUS ZwClose(HANDLE);
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI VOID ExFreePoolWithTag(PVOID, ULONG);

/* MinGW's ntddk.h defines these as macros over HALDISPATCH; the original
 * binary reads HalDispatchTable+0x8 (= HalQuerySystemInformation) directly,
 * so drop the macros and use the struct. */
#undef HalQuerySystemInformation
#undef HalDispatchTable
#undef HALDISPATCH
extern NTKERNELAPI HAL_DISPATCH HalDispatchTable;

typedef NTSTATUS (NTAPI *PMEM_HAL_QUERY)(ULONG Level, ULONG Size, PVOID Buffer, PULONG OutLen);

/* ------------------------------------------------------------------ */
/* Device extension (layout matches the original, 0x78 bytes)          */
/* ------------------------------------------------------------------ */

typedef struct _PMEM_RANGE_NODE {
    LIST_ENTRY Link;          /* +0x00 */
    ULONGLONG  Base;          /* +0x10 inclusive */
    ULONGLONG  End;           /* +0x18 inclusive */
} PMEM_RANGE_NODE, *PPMEM_RANGE_NODE;

typedef struct _PMEM_EXTENSION {
    ULONG            Flags;           /* +0x00 bit0: seen usage-notification; bit1: hotplug-marked */
    IO_REMOVE_LOCK   RemoveLock;      /* +0x08 */
    PDEVICE_OBJECT   LowerDevice;     /* +0x28 */
    ULONG            PowerState;      /* +0x30 last PoSetPowerState value */
    ULONG            DeviceState[7];  /* +0x34 stored from QUERY_CAPABILITIES */
    PLIST_ENTRY      RangeList;       /* +0x50 list of PMEM_RANGE_NODE */
    BOOLEAN          NoRemove;        /* +0x58 set when ranges overlap loader-reserved map */
    BOOLEAN          Pad59[7];
    UNICODE_STRING   InterfaceName;   /* +0x60 */
    PDEVICE_OBJECT   Pdo;             /* +0x70 */
} PMEM_EXTENSION, *PPMEM_EXTENSION;

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static NTSTATUS
PmemComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Touches MmGetPhysicalMemoryRanges and frees it (observed: forces the MM
 * range view to refresh around add/remove operations). */
static VOID
PmemTouchMemoryRanges(VOID)
{
    PPHYSICAL_MEMORY_RANGE ranges = MmGetPhysicalMemoryRanges();
    if (ranges != NULL) {
        ExFreePoolWithTag(ranges, 0);
    }
}

static PLIST_ENTRY
PmemAllocListHead(VOID)
{
    PLIST_ENTRY head = (PLIST_ENTRY)ExAllocatePool2(POOL_FLAG_PAGED, sizeof(LIST_ENTRY), PMEM_POOL_TAG);
    if (head != NULL) {
        InitializeListHead(head);
    }
    return head;
}

static VOID
PmemFreeRangeList(_In_opt_ PLIST_ENTRY Head)
{
    if (Head == NULL) {
        return;
    }
    while (!IsListEmpty(Head)) {
        PLIST_ENTRY entry = RemoveHeadList(Head);
        ExFreePoolWithTag(CONTAINING_RECORD(entry, PMEM_RANGE_NODE, Link), PMEM_POOL_TAG);
    }
    ExFreePoolWithTag(Head, PMEM_POOL_TAG);
}

static VOID
PmemInsertRange(_In_ PLIST_ENTRY Head, _In_ ULONGLONG Base, _In_ ULONGLONG End)
{
    PPMEM_RANGE_NODE node =
        (PPMEM_RANGE_NODE)ExAllocatePool2(POOL_FLAG_PAGED, sizeof(PMEM_RANGE_NODE), PMEM_POOL_TAG);
    if (node == NULL) {
        return;
    }
    node->Base = Base;
    node->End = End;
    InsertTailList(Head, &node->Link);
}

/* Parses a CM_RESOURCE_LIST (as returned by START_DEVICE or read from the
 * Loader Reserved ".Raw" value) into a list of inclusive address ranges.
 * Only Memory (3) and MemoryLarge (7) descriptors are taken — observed. */
static PLIST_ENTRY
PmemBuildRangeList(_In_ PCM_RESOURCE_LIST Resources)
{
    PLIST_ENTRY head = PmemAllocListHead();
    if (head == NULL) {
        return NULL;
    }

    PCM_FULL_RESOURCE_DESCRIPTOR full = Resources->List;
    for (ULONG f = 0; f < Resources->Count; f++, full++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR part = full->PartialResourceList.PartialDescriptors;
        for (ULONG p = 0; p < full->PartialResourceList.Count; p++, part++) {
            if (part->Type == CmResourceTypeMemory || part->Type == CmResourceTypeMemoryLarge) {
                ULONGLONG base = 0;
                ULONGLONG length = RtlCmDecodeMemIoResource(part, &base);
                PmemInsertRange(head, base, base + length - 1);
            }
        }
    }
    return head;
}

/* Reads a registry value into a freshly allocated buffer (caller frees).
 * Mirrors the observed two-call ZwQueryValueKey pattern. */
static NTSTATUS
PmemReadRegistryValue(_In_ HANDLE Key, _In_ PCWSTR ValueName, _Out_ PVOID *OutBuffer)
{
    UNICODE_STRING name;
    KEY_VALUE_PARTIAL_INFORMATION dummy;
    ULONG needed = 0;
    PVOID buffer;
    NTSTATUS status;

    *OutBuffer = NULL;
    RtlInitUnicodeString(&name, ValueName);

    status = ZwQueryValueKey(Key, &name, 2 /* KeyValuePartialInformation */,
                             &dummy, 0, &needed);
    if (status >= 0) {
        return STATUS_UNSUCCESSFUL;   /* observed: zero-length is an error */
    }
    if (status != STATUS_BUFFER_OVERFLOW && status != STATUS_BUFFER_TOO_SMALL) {
        return status;
    }

    buffer = ExAllocatePool2(POOL_FLAG_PAGED, needed, PMEM_POOL_TAG);
    if (buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = ZwQueryValueKey(Key, &name, 2, buffer, needed, &needed);
    if (status < 0) {
        ExFreePoolWithTag(buffer, 0);
        return status;
    }
    *OutBuffer = buffer;
    return STATUS_SUCCESS;
}

/* Builds the loader-reserved range list from the registry (NULL on failure). */
static PLIST_ENTRY
PmemReadLoaderReservedRanges(VOID)
{
    UNICODE_STRING keyName;
    OBJECT_ATTRIBUTES attrs;
    HANDLE key = NULL;
    PVOID raw = NULL;
    PLIST_ENTRY list = NULL;

    RtlInitUnicodeString(&keyName, PmemLoaderReservedKey);
    InitializeObjectAttributes(&attrs, &keyName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    if (NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attrs))) {
        if (NT_SUCCESS(PmemReadRegistryValue(key, PmemLoaderReservedValue, &raw))) {
            list = PmemBuildRangeList((PCM_RESOURCE_LIST)raw);
            ExFreePoolWithTag(raw, 0);
        }
        ZwClose(key);
    }
    return list;
}

/* Returns a new list with the ranges of A that overlap any range of B.
 * Empty list (non-NULL) when there is no overlap; NULL on allocation failure. */
static PLIST_ENTRY
PmemIntersectLists(_In_ PLIST_ENTRY A, _In_ PLIST_ENTRY B)
{
    PLIST_ENTRY out = PmemAllocListHead();
    if (out == NULL) {
        return NULL;
    }
    for (PLIST_ENTRY ea = A->Flink; ea != A; ea = ea->Flink) {
        PPMEM_RANGE_NODE na = CONTAINING_RECORD(ea, PMEM_RANGE_NODE, Link);
        for (PLIST_ENTRY eb = B->Flink; eb != B; eb = eb->Flink) {
            PPMEM_RANGE_NODE nb = CONTAINING_RECORD(eb, PMEM_RANGE_NODE, Link);
            ULONGLONG lo = na->Base > nb->Base ? na->Base : nb->Base;
            ULONGLONG hi = na->End < nb->End ? na->End : nb->End;
            if (lo <= hi) {
                PmemInsertRange(out, lo, hi);
            }
        }
    }
    return out;
}

/* Returns a new list with the parts of A not covered by B (page-granular
 * splitting, mirroring the observed structure). NULL on allocation failure. */
static PLIST_ENTRY
PmemSubtractList(_In_ PLIST_ENTRY A, _In_ PLIST_ENTRY B)
{
    PLIST_ENTRY out = PmemAllocListHead();
    if (out == NULL) {
        return NULL;
    }
    for (PLIST_ENTRY ea = A->Flink; ea != A; ea = ea->Flink) {
        PPMEM_RANGE_NODE na = CONTAINING_RECORD(ea, PMEM_RANGE_NODE, Link);
        ULONGLONG cursor = na->Base;
        for (PLIST_ENTRY eb = B->Flink; eb != B && cursor <= na->End; eb = eb->Flink) {
            PPMEM_RANGE_NODE nb = CONTAINING_RECORD(eb, PMEM_RANGE_NODE, Link);
            if (nb->End < cursor || nb->Base > na->End) {
                continue;
            }
            if (nb->Base > cursor) {
                PmemInsertRange(out, cursor, nb->Base - 1);
            }
            if (nb->End + 1 > cursor) {
                cursor = nb->End + 1;
            }
        }
        if (cursor <= na->End) {
            PmemInsertRange(out, cursor, na->End);
        }
    }
    return out;
}

/* Filters the device's range list against the loader-reserved map:
 * sets ext->NoRemove when any overlap exists (or the map is unavailable),
 * and subtracts reserved ranges from the list. Mirrors observed 0x7594. */
static VOID
PmemFilterReservedRanges(_In_ PPMEM_EXTENSION Ext, _Inout_ PLIST_ENTRY *RangeListPtr)
{
    PLIST_ENTRY reserved;
    PLIST_ENTRY overlap;
    PLIST_ENTRY filtered;

    if (*RangeListPtr == NULL) {
        return;
    }

    reserved = PmemReadLoaderReservedRanges();
    if (reserved == NULL) {
        PmemFreeRangeList(*RangeListPtr);
        *RangeListPtr = NULL;
        Ext->NoRemove = TRUE;
        return;
    }

    overlap = PmemIntersectLists(reserved, *RangeListPtr);
    if (overlap == NULL) {
        PmemFreeRangeList(*RangeListPtr);
        *RangeListPtr = NULL;
        Ext->NoRemove = TRUE;
        PmemFreeRangeList(reserved);
        return;
    }

    if (!IsListEmpty(overlap)) {
        Ext->NoRemove = TRUE;
        PmemFreeRangeList(overlap);
        filtered = PmemSubtractList(*RangeListPtr, reserved);
        if (filtered != NULL) {
            PmemFreeRangeList(*RangeListPtr);
            *RangeListPtr = filtered;
        }
        PmemFreeRangeList(reserved);
        return;
    }

    PmemFreeRangeList(overlap);
    PmemFreeRangeList(reserved);
}

/* ------------------------------------------------------------------ */
/* Memory add/remove                                                   */
/* ------------------------------------------------------------------ */

/* Snapshot of the current physical memory map as a range list (NULL on failure). */
static PLIST_ENTRY
PmemSnapshotPhysicalRanges(VOID)
{
    PPHYSICAL_MEMORY_RANGE ranges = MmGetPhysicalMemoryRanges();
    PLIST_ENTRY head;

    if (ranges == NULL) {
        return NULL;
    }
    head = PmemAllocListHead();
    if (head != NULL) {
        for (PPHYSICAL_MEMORY_RANGE r = ranges; r->NumberOfBytes.QuadPart != 0; r++) {
            ULONGLONG base = (ULONGLONG)r->BaseAddress.QuadPart;
            PmemInsertRange(head, base, base + (ULONGLONG)r->NumberOfBytes.QuadPart - 1);
        }
    }
    ExFreePoolWithTag(ranges, 0);
    return head;
}

/* Error-log write (observed: IoAllocateErrorLogEntry + formatted status/base
 * via swprintf("%I64X") + IoWriteErrorLogEntry). Kept deliberately simple. */
static VOID
PmemLogError(_In_opt_ PDEVICE_OBJECT DeviceObject, _In_ NTSTATUS Status, _In_ ULONGLONG Base)
{
    PVOID entry = IoAllocateErrorLogEntry(DeviceObject != NULL ? (PVOID)DeviceObject : NULL, 0x80);
    if (entry != NULL) {
        /* Original formats "status base" into the entry; the exact layout is
         * an internal diagnostics detail and is not behavior-critical. */
        UNREFERENCED_PARAMETER(Status);
        UNREFERENCED_PARAMETER(Base);
        IoWriteErrorLogEntry(entry);
    }
}

/* Adds every range in Ranges to the physical memory map. Per range: optional
 * pre-add callback, then MmAddPhysicalMemory with an observed halve-on-fail /
 * double-on-success chunk loop. Returns the first error, SUCCESS otherwise. */
static NTSTATUS
PmemAddMemoryRanges(_In_ PDEVICE_OBJECT DeviceObject, _In_ PLIST_ENTRY Ranges)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;
    PLIST_ENTRY snapshot;
    PLIST_ENTRY work;
    NTSTATUS firstError = STATUS_SUCCESS;
    ULONG context = 0xFF;
    DEVPROPTYPE type = 0;
    ULONG required = 0;
    ULONG value = 0;

    /* Only ranges not already present are added (observed list subtract). */
    snapshot = PmemSnapshotPhysicalRanges();
    if (snapshot == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    work = PmemSubtractList(Ranges, snapshot);
    PmemFreeRangeList(snapshot);
    if (work == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Optional context byte for the pre-add callback (devprop UINT32 <= 0xFF). */
    if (NT_SUCCESS(IoGetDevicePropertyData(ext->Pdo, &PmemPropAddContext, 0, 0,
                                           sizeof(value), &value, &required, &type)) &&
        required == sizeof(value) && type == DEVPROP_TYPE_UINT32 && value <= 0xFF) {
        context = value;
    }

    for (PLIST_ENTRY e = work->Flink; e != work; e = e->Flink) {
        PPMEM_RANGE_NODE node = CONTAINING_RECORD(e, PMEM_RANGE_NODE, Link);
        ULONGLONG base = node->Base;
        ULONGLONG remaining = node->End - node->Base + 1;
        NTSTATUS status = STATUS_SUCCESS;

        if (g_PreAddCallback != NULL) {
            ULONGLONG pages = (remaining + 0xFFF) >> 12;
            status = g_PreAddCallback(base >> 12, pages, (UCHAR)context);
            if (status < 0) {
                if (firstError >= 0) {
                    firstError = status;
                }
                continue;
            }
        }

        {
            ULONGLONG cursor = base;
            ULONGLONG chunk = remaining;
            LARGE_INTEGER start, count;

            while (remaining != 0) {
                start.QuadPart = (LONGLONG)cursor;
                count.QuadPart = (LONGLONG)chunk;
                status = MmAddPhysicalMemory(&start, &count);
                if (status >= 0) {
                    ULONGLONG added = (ULONGLONG)count.QuadPart;
                    cursor += added;
                    remaining -= added;
                    /* observed: chunk doubles after success */
                    chunk = chunk * 2;
                    if (chunk > remaining) {
                        chunk = remaining;
                    }
                } else {
                    /* observed: chunk halves (page aligned) down to 0x1000 */
                    chunk = (chunk >> 1) & 0x7FFFFFFFFFFFF000ULL;
                    if (chunk < 0x1000) {
                        PmemLogError(DeviceObject, status, cursor);
                        break;
                    }
                }
            }
        }

        if (status < 0 && firstError >= 0) {
            firstError = status;
        }
    }

    PmemFreeRangeList(work);
    return firstError;
}

/* Removes every range of Ranges that is currently present in the physical
 * memory map. STATUS_NOT_SUPPORTED is reported as STATUS_UNSUCCESSFUL
 * (observed). Returns the first error, SUCCESS otherwise. */
static NTSTATUS
PmemRemoveMemoryRanges(_In_ PLIST_ENTRY Ranges)
{
    PLIST_ENTRY snapshot;
    PLIST_ENTRY work;
    NTSTATUS firstError = STATUS_SUCCESS;

    snapshot = PmemSnapshotPhysicalRanges();
    if (snapshot == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    work = PmemIntersectLists(Ranges, snapshot);
    PmemFreeRangeList(snapshot);
    if (work == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (PLIST_ENTRY e = work->Flink; e != work; e = e->Flink) {
        PPMEM_RANGE_NODE node = CONTAINING_RECORD(e, PMEM_RANGE_NODE, Link);
        LARGE_INTEGER start, count;
        NTSTATUS status;

        start.QuadPart = (LONGLONG)node->Base;
        count.QuadPart = (LONGLONG)(node->End - node->Base + 1);
        status = MmRemovePhysicalMemory(&start, &count);
        if (status == STATUS_NOT_SUPPORTED) {
            status = STATUS_UNSUCCESSFUL;
        }
        if (status < 0) {
            firstError = status;
            break;
        }
    }

    PmemFreeRangeList(work);
    return firstError;
}

/* ------------------------------------------------------------------ */
/* IRP forwarding helpers                                              */
/* ------------------------------------------------------------------ */

/* Plain pass-down (DEVICE_CONTROL / SYSTEM_CONTROL / unhandled PNP minors). */
static NTSTATUS NTAPI
PmemForwardDown(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS NTAPI
PmemCompletionEvent(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Context, 0, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Forwards the current IRP down and waits for completion; returns the final
 * status (observed 0x76e4). */
static NTSTATUS
PmemForwardIrpSync(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;
    KEVENT event;
    NTSTATUS status;

    KeInitializeEvent(&event, SynchronizationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, PmemCompletionEvent, &event, TRUE, TRUE, TRUE);

    status = IofCallDriver(ext->LowerDevice, Irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        status = Irp->IoStatus.Status;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* PNP minor handlers                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PmemStartDevice(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;
    UCHAR hotplug = 0;
    DEVPROPTYPE type = 0;
    ULONG required = 0;
    PLIST_ENTRY ranges = NULL;

    /* Observed: refresh the MM range view, then forward down synchronously. */
    PmemTouchMemoryRanges();
    status = PmemForwardIrpSync(DeviceObject, Irp);
    if (status < 0) {
        return PmemComplete(Irp, status, 0);
    }

    /* Hot-plug-capable marker property (pid 1, BOOLEAN). */
    if (NT_SUCCESS(IoGetDevicePropertyData(ext->Pdo, &PmemPropHotplugCapable, 0, 0,
                                           sizeof(hotplug), &hotplug, &required, &type)) &&
        type == DEVPROP_TYPE_BOOLEAN && hotplug != 0) {
        ext->Flags |= 2;
        IoSetDevicePropertyData(ext->Pdo, &PmemPropHotplugMarked, 0, 0,
                                DEVPROP_TYPE_BOOLEAN, sizeof(hotplug), &hotplug);
    } else {
        if (sp->Parameters.StartDevice.AllocatedResourcesTranslated != NULL) {
            ranges = PmemBuildRangeList(sp->Parameters.StartDevice.AllocatedResourcesTranslated);
            if (ranges == NULL) {
                ext->NoRemove = TRUE;
            }
        }
        PmemFilterReservedRanges(ext, &ranges);
        if (ranges != NULL) {
            ext->RangeList = ranges;
            status = PmemAddMemoryRanges(DeviceObject, ranges);
            if (status >= 0) {
                IoSetDeviceInterfaceState(&ext->InterfaceName, TRUE);
            } else {
                PmemFreeRangeList(ranges);
                ext->RangeList = NULL;
            }
        }
        PmemTouchMemoryRanges();
    }

    PoSetPowerState(DeviceObject, DevicePowerState, (POWER_STATE){ .DeviceState = PowerDeviceD0 });
    ext->PowerState = PowerDeviceD0;
    return PmemComplete(Irp, status, 0);
}

static NTSTATUS NTAPI
PmemQueryRemove(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;
    NTSTATUS status = STATUS_SUCCESS;

    if (!(ext->Flags & 2)) {
        if (g_MemoryRemovable && !ext->NoRemove) {
            if (ext->RangeList != NULL) {
                status = PmemRemoveMemoryRanges(ext->RangeList);
                if (status < 0) {
                    /* rollback: re-add what we removed (observed) */
                    PmemAddMemoryRanges(DeviceObject, ext->RangeList);
                }
            }
        } else {
            status = STATUS_UNSUCCESSFUL;
        }
    }

    Irp->IoStatus.Status = status;
    if (status >= 0) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);
    }
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
PmemRemoveDevice(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;
    NTSTATUS status;

    if (!(ext->Flags & 1)) {
        PoSetPowerState(DeviceObject, DevicePowerState, (POWER_STATE){ .DeviceState = PowerDeviceD3 });
        ext->PowerState = PowerDeviceD0;   /* observed: stores 1, not D3 */
        if (ext->RangeList != NULL) {
            PmemRemoveMemoryRanges(ext->RangeList);
        }
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoSkipCurrentIrpStackLocation(Irp);
    status = IofCallDriver(ext->LowerDevice, Irp);

    IoReleaseRemoveLockAndWaitEx(&ext->RemoveLock, Irp, sizeof(PMEM_EXTENSION));

    if (ext->LowerDevice != NULL) {
        IoDetachDevice(ext->LowerDevice);
        ext->LowerDevice = NULL;
    }
    if (ext->RangeList != NULL) {
        PmemFreeRangeList(ext->RangeList);
        ext->RangeList = NULL;
        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
    }
    RtlFreeUnicodeString(&ext->InterfaceName);
    IoDeleteDevice(DeviceObject);
    return status;
}

static NTSTATUS NTAPI
PmemCancelRemove(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;

    PmemForwardIrpSync(DeviceObject, Irp);
    if (ext->RangeList != NULL) {
        PmemAddMemoryRanges(DeviceObject, ext->RangeList);   /* undo query-remove */
    }
    return PmemComplete(Irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI
PmemQueryStop(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    /* Memory devices cannot be stopped (observed). */
    return PmemComplete(Irp, STATUS_DEVICE_BUSY, 0);
}

static NTSTATUS NTAPI
PmemCancelStop(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PmemForwardIrpSync(DeviceObject, Irp);
    return PmemComplete(Irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI
PmemQueryCapabilities(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_CAPABILITIES caps = sp->Parameters.DeviceCapabilities.Capabilities;
    NTSTATUS status;

    status = PmemForwardIrpSync(DeviceObject, Irp);
    if (status < 0) {
        return PmemComplete(Irp, status, 0);
    }

    if (caps->Version == 1) {
        RtlCopyMemory(ext->DeviceState, caps->DeviceState, sizeof(ext->DeviceState));
        status = STATUS_SUCCESS;
    } else {
        status = STATUS_INVALID_PARAMETER;
    }
    return PmemComplete(Irp, status, 0);
}

static NTSTATUS NTAPI
PmemUsageNotification(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;

    if (ext->RangeList != NULL) {
        /* Memory with hot-added ranges is being taken into special use
         * (e.g. crash dump): the machine can no longer safely remove it.
         * Observed: disable the interface, then a deliberate bugcheck. */
        static const CHAR msg[] = "Memory module can not be surprise removed safely\n";
        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        KeBugCheckEx(PMEM_BUGCHECK, 0x10001, (ULONG_PTR)msg, (ULONG_PTR)msg, 0);
    }

    ext->Flags |= 1;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

/* minor -> handler table (observed layout; NULL = forward down) */
typedef NTSTATUS (NTAPI *PMEM_PNP_HANDLER)(PDEVICE_OBJECT, PIRP);
static const PMEM_PNP_HANDLER PmemPnpTable[IRP_MN_SURPRISE_REMOVAL + 1] = {
    /* IRP_MN_START_DEVICE              */ PmemStartDevice,
    /* IRP_MN_QUERY_REMOVE_DEVICE       */ PmemQueryRemove,
    /* IRP_MN_REMOVE_DEVICE             */ PmemRemoveDevice,
    /* IRP_MN_CANCEL_REMOVE_DEVICE      */ PmemCancelRemove,
    /* IRP_MN_STOP_DEVICE               */ NULL,
    /* IRP_MN_QUERY_STOP_DEVICE         */ PmemQueryStop,
    /* IRP_MN_CANCEL_STOP_DEVICE        */ PmemCancelStop,
    /* IRP_MN_QUERY_DEVICE_RELATIONS    */ NULL,
    /* IRP_MN_QUERY_INTERFACE           */ NULL,
    /* IRP_MN_QUERY_CAPABILITIES        */ PmemQueryCapabilities,
    /* IRP_MN_QUERY_RESOURCES           */ NULL,
    /* IRP_MN_QUERY_RESOURCES_REQUIREMENTS*/ NULL,
    /* IRP_MN_QUERY_DEVICE_TEXT         */ NULL,
    /* IRP_MN_FILTER_RESOURCE_REQUIREMENTS*/ NULL,
    /* 0x0E                             */ NULL,
    /* IRP_MN_READ_CONFIG               */ NULL,
    /* IRP_MN_WRITE_CONFIG              */ NULL,
    /* IRP_MN_EJECT                     */ NULL,
    /* IRP_MN_SET_LOCK                  */ NULL,
    /* IRP_MN_QUERY_ID                  */ NULL,
    /* IRP_MN_QUERY_PNP_DEVICE_STATE    */ NULL,
    /* IRP_MN_QUERY_BUS_INFORMATION     */ NULL,
    /* IRP_MN_DEVICE_USAGE_NOTIFICATION */ PmemUsageNotification,
    /* IRP_MN_SURPRISE_REMOVAL          */ NULL,
};

static NTSTATUS NTAPI
PmemPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    UCHAR minor = sp->MinorFunction;
    NTSTATUS status;
    PMEM_PNP_HANDLER handler = NULL;

    status = IoAcquireRemoveLockEx(&ext->RemoveLock, Irp, PmemRemoveLockTag, TRUE,
                                   sizeof(PMEM_EXTENSION));
    /* NOTE: the original proceeds even when the lock reports DELETE_PENDING
     * for PNP (only POWER checks the result); mirrored here. */

    if (minor <= IRP_MN_SURPRISE_REMOVAL) {
        handler = PmemPnpTable[minor];
    }

    if (handler != NULL) {
        status = handler(DeviceObject, Irp);
    } else {
        status = PmemForwardDown(DeviceObject, Irp);
    }

    /* Observed: the remove lock is NOT released for REMOVE_DEVICE; the
     * remove handler releases-and-waits after deleting the device. */
    if (minor != IRP_MN_REMOVE_DEVICE) {
        IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(PMEM_EXTENSION));
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Power                                                               */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PmemPowerCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;
    PNTSTATUS stored = (PNTSTATUS)Context;

    if (stored != NULL) {
        Irp->IoStatus.Status = *stored;
    }
    PoStartNextPowerIrp(Irp);
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(PMEM_EXTENSION));
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
PmemPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMEM_EXTENSION *ext = (PMEM_EXTENSION *)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;
    UCHAR minor = sp->MinorFunction;

    status = IoAcquireRemoveLockEx(&ext->RemoveLock, Irp, PmemRemoveLockTag, TRUE,
                                   sizeof(PMEM_EXTENSION));
    if (status == STATUS_DELETE_PENDING) {
        status = STATUS_NO_SUCH_DEVICE;   /* observed: 0xC0000056 - 0x48 */
        PoStartNextPowerIrp(Irp);
        return PmemComplete(Irp, status, 0);
    }

    if (sp->Parameters.Power.Type == SystemPowerState) {
        if (minor == IRP_MN_SET_POWER || minor == IRP_MN_QUERY_POWER) {
            NTSTATUS stored = STATUS_SUCCESS;
            IoCopyCurrentIrpStackLocationToNext(Irp);
            IoSetCompletionRoutine(Irp, PmemPowerCompletion, &stored, TRUE, TRUE, TRUE);
            PoCallDriver(ext->LowerDevice, Irp);
            return STATUS_PENDING;
        }
    } else if (minor == IRP_MN_SET_POWER) {
        POWER_STATE newState = sp->Parameters.Power.State;
        if (newState.DeviceState > ext->PowerState) {
            PoSetPowerState(DeviceObject, DevicePowerState, newState);
            ext->PowerState = newState.DeviceState;
        }
    }

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    status = PoCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(PMEM_EXTENSION));
    return status;
}

/* ------------------------------------------------------------------ */
/* AddDevice / DriverEntry                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PmemAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT dev = NULL;
    PMEM_EXTENSION *ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject,
                            sizeof(PMEM_EXTENSION),
                            NULL,
                            FILE_DEVICE_MEMORY,
                            0,
                            FALSE,
                            &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PMEM_EXTENSION *)dev->DeviceExtension;
    ext->Pdo = PhysicalDeviceObject;
    RtlInitUnicodeString(&ext->InterfaceName, NULL);

    status = IoRegisterDeviceInterface(PhysicalDeviceObject, &PmemInterfaceGuid,
                                       NULL, &ext->InterfaceName);
    if (NT_SUCCESS(status)) {
        ext->LowerDevice = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
        if (ext->LowerDevice == NULL) {
            status = STATUS_NO_SUCH_DEVICE;
        }
    }
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(dev);
        return status;
    }

    IoInitializeRemoveLockEx(&ext->RemoveLock, PMEM_POOL_TAG, 1, 20, sizeof(PMEM_EXTENSION));

    dev->Flags |= (PhysicalDeviceObject->Flags & DO_POWER_PAGABLE);
    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING keyName;
    OBJECT_ATTRIBUTES attrs;
    HANDLE key = NULL;
    PVOID value = NULL;
    CHAR halBuffer[PMEM_HAL_BUFLEN];
    ULONG outLen = 0;

    UNREFERENCED_PARAMETER(RegistryPath);

    /* "Memory Removable" DWORD gates the removable path (observed: first
     * byte of the REG_DWORD value is stored). */
    RtlInitUnicodeString(&keyName, PmemMemMgmtKey);
    InitializeObjectAttributes(&attrs, &keyName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attrs))) {
        if (NT_SUCCESS(PmemReadRegistryValue(key, PmemMemRemovableValue, &value))) {
            PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)value;
            if (info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG)) {
                g_MemoryRemovable = (info->Data[0] != 0);
            }
            ExFreePoolWithTag(value, 0);
        }
        ZwClose(key);
    }

    /* HAL information query (level 0xB, 64-byte buffer). Failure is
     * non-fatal; the original only writes an error-log entry. */
    {
        PMEM_HAL_QUERY halQuery = (PMEM_HAL_QUERY)HalDispatchTable.HalQuerySystemInformation;
        if (halQuery != NULL) {
            NTSTATUS status = halQuery(PMEM_HAL_LEVEL, PMEM_HAL_BUFLEN, halBuffer, &outLen);
            if (status < 0) {
                PmemLogError(NULL, status, 0);
            }
        }
    }

    DriverObject->MajorFunction[IRP_MJ_PNP] = PmemPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = PmemPowerDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PmemForwardDown;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = PmemForwardDown;
    DriverObject->DriverExtension->AddDevice = PmemAddDevice;
    /* Observed: no DriverUnload — the driver cannot be unloaded. */

    return STATUS_SUCCESS;
}

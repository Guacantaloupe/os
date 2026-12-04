/*
 * acpidev.c — Clean-room C reimplementation of Microsoft's AcpiDev.sys
 *             ("ACPI Devices Driver" — the ACPI Generic Event Device / GED
 *              function driver), x64, analyzed from Windows 11 build
 *              10.0.26100.9818 (VERSIONINFO InternalName AcpiDev.sys).
 *
 * Methodology: black-box static analysis only (objdump -x/-d/-s). No Microsoft
 * source or decompiler output used. Evidence: ../../analysis/acpiDev_analysis.md
 *
 * What the driver is: a WDM function driver that sits on an ACPI GED child
 * device (PDO) and turns firmware-described events into OS-visible device
 * state. Firmware describes its event capabilities by a set of ACPI packages
 * that the ACPI bus driver exposes through two bus IOCTLs:
 *
 *   0x32c020  'AeiH' request  -> 'AeiG' reply (a length-prefixed blob of
 *             ACPI packages; each package ends with the 4-byte name "_EVT"
 *             followed by one value byte)
 *   0x32c004  'AeiB'/'AeiI'   -> evaluate one method: "_Lxx"/"_Exx" (from the
 *             L/E namespace letter and the two hex digits of a device number)
 *             or the shared "_EVT" method with a dword argument. Up to four
 *             attempts; OBJECT_NAME_NOT_FOUND / NO_SUCH_DEVICE stop retrying.
 *
 * On top of that the driver keeps a 0x20-byte entry per enumerated GED child,
 * matches every child against the firmware event lists ('L' values first, then
 * 'E' values), registers a notification per matched child, and enables or
 * disables all of them on system power transitions: S0 enables, S1..S5
 * disables.
 *
 * The original is KMDF; every observable behavior is reproduced here in plain
 * WDM idiom (same approach as acpitime/gencounter/displaymux):
 *  - FDO attached to the GED PDO, no name, control device interface
 *    {417c51c2-c0ed-4934-b471-6cc232e3b02b} (bytes verified at .rdata 0x4258).
 *  - PrepareHardware builds the entry table, parses the 'AeiG' blob, matches
 *    children, registers notifications; ReleaseHardware frees the table and
 *    the parsed value array (pool tag 'GEDx', paged).
 *  - IRP_MJ_POWER is preprocessed: Parameters.Power.Type must be
 *    SystemPowerState, then State == PowerSystemWorking -> enable every entry,
 *    State in S1..Shutdown -> disable every entry (observed switch on
 *    (State - 1): 0 -> enable, 1..5 -> disable, everything else ignored), and
 *    the IRP is passed down with the current stack location skipped.
 *  - IRP_MN_QUERY_INTERFACE hands out the three-slot control table: two no-op
 *    stubs (0x2180) and one real callback (0x1bc0) that addresses an entry by
 *    its enumeration index and overwrites that entry's "do not drive" byte.
 *
 * Documented gaps (marked inline): the ACPI GED blob framing beyond the header
 * and per-package {flags,length,data} chain is not fully recoverable from the
 * binary (the per-package payload is an opaque ACPI object); the notification
 * transport that pairs an entry with an ACPI interrupt object, and the exact
 * KMDF object used for the per-entry start/stop pair (function-table slots
 * 0x490/0x498), are KMDF-private. The Wil feature-provider tables are empty
 * placeholders in the image (all-zero at .rdata 0x4ce0) and are reproduced as
 * structure only.
 *
 * KMDF/FxStub, WPP and CRT boilerplate are omitted per project methodology.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_BUFFER_OVERFLOW
#define STATUS_BUFFER_OVERFLOW ((NTSTATUS)0x80000005L)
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
#ifndef STATUS_OBJECT_NAME_NOT_FOUND
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034L)
#endif
#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif

/* Not declared by the MinGW DDK headers (project convention, see pnpmem.c). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Returned when an 'AeiG' reply fails validation (observed 0xc014000f at
 * 0x8e3d / 0x8ff5 — the driver's generic "malformed ACPI response" code). */
#define STATUS_ACPI_REPLY_INVALID ((NTSTATUS)0xC014000FL)

#define CD_POOL_TAG     0x78444547u   /* 'GEDx' — observed Ex*Pool tag */
#define CD_BUS_METHOD   0x0032c004u   /* ACPI method evaluation IOCTL */
#define CD_BUS_GED      0x0032c020u   /* ACPI GED event-query IOCTL */

/* Envelope signatures (observed immediates). */
#define CD_SIG_AEIH     0x48696541u   /* 'AeiH' GED query request */
#define CD_SIG_AEIG     0x47696541u   /* 'AeiG' GED query reply */
#define CD_SIG_AEII     0x49696541u   /* 'AeiI' method evaluate (typed) */
#define CD_SIG_AEIB     0x42696541u   /* 'AeiB' method evaluate (by name) */
#define CD_METHOD_EVT   0x5456455fL   /* '_EVT' */

/* The two namespace letters (a 2-byte "LE" table at .rdata, indexed by the
 * event key's LetterIndex field). */
#define CD_LETTER_TABLE "LE"

/* Device class value that is enumerated into the entry table (0x9f30). */
#define CD_CHILD_CLASS  2

/* Entry-table stride and field offsets (observed in 0x9f30 / 0x9690). */
#define CD_ENTRY_SIZE   0x20

/* Device interface GUID (bytes observed at .rdata 0x4258):
 * {417c51c2-c0ed-4934-b471-6cc232e3b02b}. */
static const GUID CdInterfaceGuid =
    { 0x417c51c2, 0xc0ed, 0x4934, { 0xb4, 0x71, 0x6c, 0xc2, 0x32, 0xe3, 0xb0, 0x2b } };

/* ------------------------------------------------------------------ */
/* Wire structures                                                     */
/* ------------------------------------------------------------------ */

/* 'AeiH' request: exactly 0x10 bytes (0x8d8c-0x8dd6). */
typedef struct _CD_GED_REQUEST {
    ULONG   Signature;    /* 'AeiH' */
    ULONG   Version;      /* 1 */
    ULONG64 Reserved;     /* 0 */
} CD_GED_REQUEST, *PCD_GED_REQUEST;

/* Probe reply: 0x14 bytes is offered; only the first 8 are inspected
 * (signature and total length). */
typedef struct _CD_GED_REPLY {
    ULONG Signature;      /* 'AeiG' */
    ULONG Length;         /* total blob size the bus wants to return */
    UCHAR Payload[0x0c];
} CD_GED_REPLY, *PCD_GED_REPLY;

/* Method-evaluation envelope: 0xc bytes, shared by both request forms
 * (0x9806-0x9848). */
typedef struct _CD_METHOD_REQUEST {
    ULONG Signature;      /* 'AeiI' for _EVT, 'AeiB' for _Lxx/_Exx */
    ULONG Name;           /* first four characters of the method name */
    ULONG Argument;       /* _EVT argument; 0 for _Lxx/_Exx */
} CD_METHOD_REQUEST, *PCD_METHOD_REQUEST;

/* Event key: the leaf of the driver's internal device model
 * (0x97f0-0x9812). Only these three fields are ever read. */
typedef struct _CD_EVENT_KEY {
    ULONG   Value;        /* +0x00  device number (the xx of _Lxx/_Exx) */
    ULONG   LetterIndex;  /* +0x04  index into "LE" (0 = L, 1 = E) */
    ULONG   Reserved08;   /* +0x08 */
    ULONG   Reserved0c;   /* +0x0c */
    BOOLEAN IsEvent;      /* +0x10  nonzero -> evaluate the shared _EVT */
    UCHAR   Reserved11[7];
} CD_EVENT_KEY, *PCD_EVENT_KEY;

/* One entry of the driver's device table, 0x20 bytes exactly as written by
 * 0x9f30 and consumed by 0x9690 / 0x998c / 0x1bc0. */
typedef struct _CD_DEVICE_ENTRY {
    ULONG   Value;        /* +0x00  dword copied from the per-child object */
    ULONG   Type;         /* +0x04  bit 0 of the child flags word */
    PVOID   Target;       /* +0x08  per-entry notification object (GAP) */
    UCHAR   MatchState;   /* +0x10  1 = child has no firmware event method */
    UCHAR   Flags;        /* +0x11  bit 5 of the child flags word */
    UCHAR   Reserved12[2];
    ULONG   Active;       /* +0x14  last commanded state (xchg target) */
    UCHAR   Skip;         /* +0x18  1 = entry must not be driven */
    UCHAR   Reserved19[3];
    ULONG   Index;        /* +0x1c  position in enumeration order */
} CD_DEVICE_ENTRY, *PCD_DEVICE_ENTRY;

typedef char CD_ENTRY_SIZE_CHECK[(sizeof(CD_DEVICE_ENTRY) == CD_ENTRY_SIZE) ? 1 : -1];

/* The table pair. The original embeds this block at context offset 0x08 and
 * keeps the last commanded state in a byte at block offset 0x80. */
typedef struct _CD_DEVICE_LIST {
    ULONG             Count;          /* +0x00 */
    ULONG             Reserved04;     /* +0x04 */
    PCD_DEVICE_ENTRY  Entries;        /* +0x08 */
    UCHAR             Reserved10[0x70];
    BOOLEAN           Enabled;        /* +0x80  last commanded state */
} CD_DEVICE_LIST, *PCD_DEVICE_LIST;

/* Per-child descriptor. The original reads two parallel KMDF collections and
 * zips them by index (0x9f30); both halves are folded into one array here.
 * GAP: the collection items are KMDF objects whose identity is not
 * recoverable — only the byte offsets that are actually dereferenced are
 * reproduced. */
typedef struct _CD_CHILD_DESCRIPTOR {
    UCHAR   Class;        /* +0x00  only CD_CHILD_CLASS is enumerated */
    UCHAR   Reserved01;
    USHORT  Flags;        /* +0x02  bit 0 -> entry Type, bit 5 -> entry Flags */
    ULONG   Reserved04;
    ULONG   Value;        /* +0x08  copied into the entry */
    BOOLEAN Present;      /* second collection member present for this slot */
} CD_CHILD_DESCRIPTOR, *PCD_CHILD_DESCRIPTOR;

/* Control-interface callback 0x1bc0: address an entry by enumeration index
 * and overwrite its "do not drive" byte. */
typedef struct _CD_INDEX_STATE {
    ULONG   Index;        /* +0x00 */
    BOOLEAN Skip;         /* +0x04 */
    UCHAR   Reserved05[3];
} CD_INDEX_STATE, *PCD_INDEX_STATE;

#define CD_MAX_CHILDREN 64

typedef struct _CD_EXTENSION {
    PDEVICE_OBJECT     Self;
    PDEVICE_OBJECT     LowerDevice;
    UNICODE_STRING     InterfaceName;
    CD_DEVICE_LIST     List;
    PCD_CHILD_DESCRIPTOR Children;      /* GAP: original uses two collections */
    ULONG              ChildCount;
    PULONG             EventValues;     /* 'L' values then 'E' values */
    ULONG              EventCountL;
    ULONG              EventCountE;
    BOOLEAN            EvtSupported;    /* firmware exposes the shared _EVT */
    BOOLEAN            AllowUnmatched;  /* observed context dword at +0x18 */
    PINTERFACE         Interface;
} CD_EXTENSION, *PCD_EXTENSION;

/* The control interface handed out through IRP_MN_QUERY_INTERFACE: two no-op
 * slots (0x2180, a bare `xor eax,eax; ret`) and the real callback 0x1bc0. */
typedef BOOLEAN (NTAPI *PCD_SET_INDEX_STATE)(PVOID Context, PCD_INDEX_STATE State);

typedef struct _CD_CONTROL_INTERFACE {
    USHORT              Size;
    USHORT              Version;
    PVOID               Context;
    PINTERFACE_REFERENCE  InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;
    PCD_SET_INDEX_STATE SetIndexState;   /* real callback (0x1bc0) */
} CD_CONTROL_INTERFACE, *PCD_CONTROL_INTERFACE;

static CD_CONTROL_INTERFACE g_ControlInterface;

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static NTSTATUS
CdComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/*
 * Format the method name the way the original does at 0x97f6-0x9841:
 *     _vsnprintf(buffer, 5, "_%c%02X", "LE"[LetterIndex], Value)
 * The 5-byte buffer means the result is always four characters plus a NUL;
 * values wider than a byte therefore lose their low digits, exactly as the
 * original does.
 */
static VOID
CdFormatMethodName(_Out_writes_(5) PCHAR Buffer, _In_ ULONG LetterIndex, _In_ ULONG Value)
{
    static const CHAR digits[] = "0123456789ABCDEF";
    CHAR reversed[10];
    ULONG length = 0;
    ULONG v = Value;
    ULONG i;

    do {
        reversed[length++] = digits[v & 0x0f];
        v >>= 4;
    } while (v != 0 && length < sizeof(reversed));
    while (length < 2) {                 /* "%02X" minimum width */
        reversed[length++] = '0';
    }

    Buffer[0] = '_';
    Buffer[1] = (LetterIndex == 1) ? 'E' : 'L';
    for (i = 0; i < 2; i++) {
        Buffer[2 + i] = reversed[length - 1 - i];
    }
    Buffer[4] = '\0';
}

/* ------------------------------------------------------------------ */
/* ACPI bus transport                                                  */
/* ------------------------------------------------------------------ */

/* Synchronous IOCTL to the attached ACPI bus device — the WDM form of the
 * WdfIoTargetSendIoctlSynchronously wrapper at 0x2340 (function slots
 * 0x5d0/0x720 in the original's WDF dispatch table). */
static NTSTATUS
CdSendBusIoctl(_In_ PCD_EXTENSION Ext, _In_ ULONG IoControlCode,
               _In_reads_bytes_opt_(InLength) PVOID InBuffer, _In_ ULONG InLength,
               _Out_writes_bytes_opt_(OutLength) PVOID OutBuffer, _In_ ULONG OutLength,
               _Out_opt_ PULONG_PTR Information)
{
    KEVENT event;
    IO_STATUS_BLOCK iosb;
    PIRP irp;
    NTSTATUS status;

    KeInitializeEvent(&event, SynchronizationEvent, FALSE);
    irp = IoBuildDeviceIoControlRequest(IoControlCode, Ext->LowerDevice,
                                        InBuffer, InLength, OutBuffer, OutLength,
                                        FALSE, &event, &iosb);
    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = IofCallDriver(Ext->LowerDevice, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        status = iosb.Status;
    }
    if (Information != NULL) {
        *Information = iosb.Information;
    }
    return status;
}

/*
 * 'AeiH' GED event query (0x8d0c). Two round trips by construction: a 0x10-byte
 * request with a 0x14-byte probe reply, and — only if the bus answered
 * STATUS_BUFFER_OVERFLOW — a second request with the announced size.
 *
 * Contract, as observed:
 *   status != STATUS_BUFFER_OVERFLOW          -> STATUS_ACPI_REPLY_INVALID
 *   probe.Signature != 'AeiG'                 -> STATUS_ACPI_REPLY_INVALID
 *   probe.Length < 0x14                       -> STATUS_ACPI_REPLY_INVALID
 *   allocation failure                        -> STATUS_NO_MEMORY
 *   second send failure                       -> that status, buffer freed
 *   reply.Signature != 'AeiG' ||
 *   reply.Length == 0 ||
 *   bytes returned != announced size          -> STATUS_ACPI_REPLY_INVALID
 * On success the caller owns a paged 'GEDx' buffer.
 */
static NTSTATUS
CdQueryGedEvents(_In_ PCD_EXTENSION Ext,
                 _Outptr_result_bytebuffer_(*Length) PVOID *Buffer,
                 _Out_ PULONG Length)
{
    CD_GED_REQUEST request;
    CD_GED_REPLY probe;
    PCD_GED_REPLY reply;
    ULONG needed;
    ULONG_PTR returned = 0;
    NTSTATUS status;

    *Buffer = NULL;
    *Length = 0;

    request.Signature = CD_SIG_AEIH;
    request.Version = 1;
    request.Reserved = 0;

    RtlZeroMemory(&probe, sizeof(probe));
    status = CdSendBusIoctl(Ext, CD_BUS_GED, &request, sizeof(request),
                            &probe, sizeof(probe), NULL);
    if (status != STATUS_BUFFER_OVERFLOW) {
        return STATUS_ACPI_REPLY_INVALID;
    }
    if (probe.Signature != CD_SIG_AEIG || probe.Length < sizeof(CD_GED_REPLY)) {
        return STATUS_ACPI_REPLY_INVALID;
    }

    needed = probe.Length;
    reply = (PCD_GED_REPLY)ExAllocatePool2(POOL_FLAG_PAGED, needed, CD_POOL_TAG);
    if (reply == NULL) {
        return STATUS_NO_MEMORY;
    }

    status = CdSendBusIoctl(Ext, CD_BUS_GED, &request, sizeof(request),
                            reply, needed, &returned);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(reply, CD_POOL_TAG);
        return status;
    }

    if (reply->Signature != CD_SIG_AEIG ||
        reply->Length == 0 ||
        returned != (ULONG_PTR)needed) {
        ExFreePoolWithTag(reply, CD_POOL_TAG);
        return STATUS_ACPI_REPLY_INVALID;
    }

    *Buffer = reply;
    *Length = needed;
    return STATUS_SUCCESS;
}

/*
 * Evaluate one firmware method (0x9760). Both forms share the 0xc-byte
 * envelope; only the signature, the name and the presence of the argument
 * differ. Four attempts are made, and two statuses abort immediately. The
 * result is a boolean: "the bus reported plain success".
 */
static BOOLEAN
CdEvaluateEventMethod(_In_ PCD_EXTENSION Ext, _In_ PCD_EVENT_KEY Key)
{
    CD_METHOD_REQUEST request;
    CHAR name[5];
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    ULONG attempt;

    RtlZeroMemory(&request, sizeof(request));
    if (Key->IsEvent) {
        request.Signature = CD_SIG_AEII;
        request.Name = CD_METHOD_EVT;
        request.Argument = Key->Value;
    } else {
        CdFormatMethodName(name, Key->LetterIndex, Key->Value);
        request.Signature = CD_SIG_AEIB;
        RtlCopyMemory(&request.Name, name, sizeof(ULONG));
        request.Argument = 0;
    }

    for (attempt = 0; attempt < 4; attempt++) {
        status = CdSendBusIoctl(Ext, CD_BUS_METHOD, &request, sizeof(request),
                                NULL, 0, NULL);
        if (status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_NO_SUCH_DEVICE) {
            break;                        /* observed 0x98b7-0x98c3 */
        }
        if (status == STATUS_SUCCESS) {
            break;                        /* observed 0x98c5 */
        }
    }

    return (BOOLEAN)(status == STATUS_SUCCESS);   /* observed `sete` at 0x9957 */
}

/* ------------------------------------------------------------------ */
/* Firmware event lists                                                */
/* ------------------------------------------------------------------ */

typedef struct _CD_GED_PACKAGE {
    ULONG Flags;          /* +0x00  bit 0 set -> package is not an event */
    ULONG Length;         /* +0x04  payload length; next package = this + 8 */
    UCHAR Payload[1];     /* +0x08 */
} CD_GED_PACKAGE, *PCD_GED_PACKAGE;

/* A package payload that describes an event ends with "_EVT" and one value
 * byte (0x9296-0x92a1 compares the last four payload bytes against '_EVT'). */
#define CD_PACKAGE_TAIL 5

/* The package chain starts right after the first two dwords, which is also
 * where the blob's own length field sits (0x91cc reads it as the package
 * count: `mov 0x4(%r13),%r9d` then starts at `lea 0x8(%r13),%rdx`). */
#define CD_GED_HEADER_SIZE 8

static int
CdHexValue(_In_ UCHAR Character)
{
    if (Character >= '0' && Character <= '9') {
        return Character - '0';
    }
    if (Character >= 'A' && Character <= 'F') {
        return Character - 'A' + 10;
    }
    if (Character >= 'a' && Character <= 'f') {
        return Character - 'a' + 10;
    }
    return -1;
}

/*
 * Scan one package payload. With Values == NULL the pass only counts, so the
 * 'L' half can be laid out before the 'E' half on the second pass. A payload
 * whose last four bytes are "_EVT" marks the device as exposing the shared
 * method (0x9296-0x92a1).
 */
static VOID
CdScanPayload(_In_reads_(Length) const UCHAR *Payload, _In_ ULONG Length,
              _Out_writes_opt_(Capacity) PULONG Values, _In_ ULONG Capacity,
              _In_ ULONG LBase, _Inout_ PULONG LCount, _Inout_ PULONG ECount,
              _Inout_ PBOOLEAN EvtCapable)
{
    ULONG i;

    if (EvtCapable != NULL && Length >= CD_PACKAGE_TAIL) {
        ULONG tail = 0;

        RtlCopyMemory(&tail, Payload + Length - CD_PACKAGE_TAIL, sizeof(tail));
        if (tail == (ULONG)CD_METHOD_EVT) {
            *EvtCapable = TRUE;
        }
    }

    for (i = 0; i + 4 <= Length; i++) {
        int high, low;
        ULONG value;

        if (Payload[i] != '_' || (Payload[i + 1] != 'L' && Payload[i + 1] != 'E')) {
            continue;
        }
        high = CdHexValue(Payload[i + 2]);
        low = CdHexValue(Payload[i + 3]);
        if (high < 0 || low < 0) {
            continue;
        }
        value = ((ULONG)high << 4) | (ULONG)low;
        if (Payload[i + 1] == 'L') {
            if (Values != NULL && LBase != 0 && *LCount < LBase) {
                Values[*LCount] = value;
            }
            (*LCount)++;
        } else {
            if (Values != NULL && LBase + *ECount < Capacity) {
                Values[LBase + *ECount] = value;
            }
            (*ECount)++;
        }
        i += 3;
    }
}

/* Walk the chain {flags, length, payload[length]} from blob + 8 and feed each
 * payload to the scanner. Truncated chains stop the walk. */
static VOID
CdWalkPackages(_In_reads_bytes_(BlobLength) PVOID Blob, _In_ ULONG BlobLength,
               _In_ ULONG Count,
               _Out_writes_opt_(Capacity) PULONG Values, _In_ ULONG Capacity,
               _In_ ULONG LBase, _Inout_ PULONG LCount, _Inout_ PULONG ECount,
               _Inout_ PBOOLEAN EvtCapable)
{
    PUCHAR cursor = (PUCHAR)Blob + CD_GED_HEADER_SIZE;
    PUCHAR end = (PUCHAR)Blob + BlobLength;
    ULONG i;

    for (i = 0; i < Count; i++) {
        PCD_GED_PACKAGE package = (PCD_GED_PACKAGE)cursor;
        PUCHAR next;

        if ((PUCHAR)(package + 1) > end) {
            break;
        }
        next = cursor + 2 * sizeof(ULONG) + package->Length;
        if (next > end || next < cursor) {
            break;
        }
        CdScanPayload(package->Payload, package->Length, Values, Capacity,
                      LBase, LCount, ECount, EvtCapable);
        cursor = next;
    }
}

/*
 * Parse the 'AeiG' blob into the two value lists the matcher needs (0x91cc +
 * 0x904c). Layout: header {signature, package count} then packages of
 * {flags, length, payload[length]}; the next package begins at
 * current + 8 + length.
 *
 * Recovered rules:
 *   - a package whose payload is at least CD_PACKAGE_TAIL bytes long and ends
 *     with "_EVT" marks the device as _EVT-capable (the trailing byte is the
 *     shared-method result);
 *   - every "_Lxx" / "_Exx" name found in a payload contributes its two hex
 *     digits to the 'L' or 'E' list, 'L' values first — matching the two
 *     counts at context +0x28/+0x2c and the halved search 0x998c performs.
 * GAP: payloads are opaque ACPI objects (packages, buffers, strings) and the
 * scanner's exact tolerance for them is not recoverable; this reproduces the
 * name-scan contract and leaves object framing uninterpretted.
 */
static NTSTATUS
CdParseEventNames(_In_ PCD_EXTENSION Ext)
{
    PVOID blob = NULL;
    ULONG blobLength = 0;
    PCD_GED_REPLY header;
    ULONG count;
    ULONG capacity;
    PULONG values;
    ULONG countL = 0, countE = 0;
    ULONG totalL, totalE;
    BOOLEAN evtCapable = FALSE;
    NTSTATUS status;

    status = CdQueryGedEvents(Ext, &blob, &blobLength);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    header = (PCD_GED_REPLY)blob;
    count = header->Length;
    if (count == 0 || blobLength <= CD_GED_HEADER_SIZE) {
        ExFreePoolWithTag(blob, CD_POOL_TAG);
        return STATUS_SUCCESS;
    }

    /* Pass 1: count 'L' and 'E' names so the lists can be laid out
     * contiguously ('L' first) as the matcher expects. */
    CdWalkPackages(blob, blobLength, count, NULL, 0, 0, &countL, &countE, &evtCapable);
    totalL = countL;
    totalE = countE;

    if (totalL + totalE != 0) {
        capacity = totalL + totalE;
        values = (PULONG)ExAllocatePool2(POOL_FLAG_PAGED,
                                         (SIZE_T)capacity * sizeof(ULONG),
                                         CD_POOL_TAG);
        if (values == NULL) {
            ExFreePoolWithTag(blob, CD_POOL_TAG);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlZeroMemory(values, (SIZE_T)capacity * sizeof(ULONG));

        /* Pass 2: fill. */
        countL = 0;
        countE = 0;
        CdWalkPackages(blob, blobLength, count, values, capacity, totalL,
                       &countL, &countE, &evtCapable);

        Ext->EventValues = values;
        Ext->EventCountL = (countL < totalL) ? countL : totalL;
        Ext->EventCountE = (countE < totalE) ? countE : totalE;
    }

    Ext->EvtSupported = evtCapable;
    ExFreePoolWithTag(blob, CD_POOL_TAG);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Device table                                                        */
/* ------------------------------------------------------------------ */

/*
 * Count the GED children (0x9b9d-0x9be0): the original walks a KMDF collection
 * and counts items whose class byte is CD_CHILD_CLASS. Zero matches is a hard
 * failure (STATUS_UNSUCCESSFUL).
 */
static ULONG
CdCountChildren(_In_ PCD_EXTENSION Ext)
{
    ULONG i;
    ULONG count = 0;

    for (i = 0; i < Ext->ChildCount; i++) {
        if (Ext->Children[i].Class == CD_CHILD_CLASS) {
            count++;
        }
    }
    return count;
}

/*
 * Fill the entries (0x9f30). Only class-2 children are described; a slot whose
 * second collection member is missing becomes the all-zero/0xffffffff entry.
 */
static VOID
CdFillEntries(_In_ PCD_EXTENSION Ext)
{
    ULONG i;

    for (i = 0; i < Ext->List.Count; i++) {
        PCD_DEVICE_ENTRY entry = &Ext->List.Entries[i];
        PCD_CHILD_DESCRIPTOR child = &Ext->Children[i];

        if (child->Class != CD_CHILD_CLASS) {
            continue;                     /* slot left as allocated */
        }
        if (!child->Present) {
            entry->Value = 0xffffffffu;
            entry->Type = 0;
            entry->Active = 0;
            continue;
        }
        entry->Value = child->Value;
        entry->Index = i;
        if (child->Flags & 0x0020) {
            entry->Flags = 1;
        }
        entry->Type = child->Flags & 0x0001;
        entry->Active = 1;                /* observed `movl $1,0x10` */
    }
}

/*
 * Match every entry against the firmware lists (0x998c). Type 1 searches the
 * 'L' half, everything else the 'E' half; the offset inside the half must
 * stay inside its count. An unmatched entry is fatal unless the context's
 * "allow unmatched" dword is set, in which case the entry is marked and kept.
 */
static NTSTATUS
CdMatchDevices(_In_ PCD_EXTENSION Ext)
{
    ULONG i;

    for (i = 0; i < Ext->List.Count; i++) {
        PCD_DEVICE_ENTRY entry = &Ext->List.Entries[i];
        ULONG start, span, j;
        BOOLEAN found = FALSE;

        if (entry->Type == 1) {
            start = 0;
            span = Ext->EventCountL;
        } else {
            start = Ext->EventCountL;
            span = Ext->EventCountE;
        }

        for (j = start; j < start + span; j++) {
            if (Ext->EventValues[j] == entry->Value) {
                found = TRUE;
                break;
            }
        }
        if (found) {
            entry->MatchState = 0;
            continue;
        }
        if (!Ext->AllowUnmatched) {
            return STATUS_UNSUCCESSFUL;
        }
        entry->MatchState = 1;            /* observed 0x9a67 */
    }
    return STATUS_SUCCESS;
}

/*
 * Per-entry notification object (0x94cc). The original builds an object per
 * matched entry and stores the method evaluator (0x9760) inside it as a
 * callback pointer — observed at 0x9542 (`lea 0x140009760` stored into the
 * object at -0x21(%rbp)). Only that shape is recoverable: the transport that
 * hands the object to the ACPI bus is bus-private.
 */
typedef struct _CD_EVENT_TARGET {
    CD_EVENT_KEY Key;                     /* evaluator input */
    PCD_EXTENSION Ext;
    BOOLEAN (*Evaluate)(PCD_EXTENSION, PCD_EVENT_KEY);   /* 0x9760 */
} CD_EVENT_TARGET, *PCD_EVENT_TARGET;

/*
 * Build the per-entry object (0x94cc). Entries already marked as unmatched are
 * skipped; everything else gets an object whose callback is the recovered
 * method evaluator, and the object handle is published in entry+0x08 — the
 * slot 0x9690 later hands to the start/stop pair.
 */
static NTSTATUS
CdRegisterEvent(_In_ PCD_EXTENSION Ext, _In_ PCD_DEVICE_ENTRY Entry)
{
    PCD_EVENT_TARGET target;

    target = (PCD_EVENT_TARGET)ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*target),
                                               CD_POOL_TAG);
    if (target == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(target, sizeof(*target));

    target->Ext = Ext;
    target->Key.Value = Entry->Value;
    /* Type 1 selects the 'L' half of the firmware list, i.e. "LE"[0]. */
    target->Key.LetterIndex = (Entry->Type == 1) ? 0 : 1;
    /* INFERRED: which entry field receives the blob's _EVT capability byte is
     * not recoverable; the two evaluation forms are fully decoded, so the
     * capability decides which one the stored callback would use. */
    target->Key.IsEvent = Ext->EvtSupported;
    target->Evaluate = CdEvaluateEventMethod;

    Entry->Target = target;
    return STATUS_SUCCESS;
}

static NTSTATUS
CdRegisterEvents(_In_ PCD_EXTENSION Ext)
{
    ULONG i;
    NTSTATUS status;

    for (i = 0; i < Ext->List.Count; i++) {
        PCD_DEVICE_ENTRY entry = &Ext->List.Entries[i];

        if (entry->MatchState != 0) {
            continue;
        }
        status = CdRegisterEvent(Ext, entry);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Enable / disable (0x9690)                                           */
/* ------------------------------------------------------------------ */

/*
 * Per-entry start/stop. The original calls WDF dispatch slots 0x490/0x498 with
 * the driver handle and the entry's object, then stores the previous state
 * word into entry+0x14 with an xchg. Only the state word is observable here;
 * the object-level effect is a GAP.
 */
static VOID
CdSetEventState(_In_ PCD_DEVICE_ENTRY Entry, _In_ BOOLEAN Enable)
{
    Entry->Active = Enable ? 1 : 0;       /* observed `xchg %eax,0x14(%rbx)` */
}

/*
 * Drive every entry (0x9690). Entries whose Skip byte is set are left alone.
 * The routine always reports success.
 */
static NTSTATUS
CdEnableAll(_In_ PCD_DEVICE_LIST List, _In_ BOOLEAN Enable)
{
    ULONG i;

    for (i = 0; i < List->Count; i++) {
        PCD_DEVICE_ENTRY entry = &List->Entries[i];

        if (entry->Skip) {
            continue;
        }
        CdSetEventState(entry, Enable);
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power (0x1020 preprocess -> 0x9e9c)                                 */
/* ------------------------------------------------------------------ */

/*
 * System power state change (0x9e9c). Only system-level power IRPs are
 * considered (Parameters.Power.Type == SystemPowerState); the observed switch
 * is on (SystemState - 1): 0 -> enable everything, 1..5 -> disable everything,
 * anything else is ignored. With SYSTEM_POWER_STATE that is S0 = enable and
 * S1..S5 = disable.
 *
 * Note: ../../analysis/acpiDev_analysis.md originally recorded the preprocess
 * registration as IRP_MJ_SYSTEM_CONTROL; the immediate at 0x81f7 is 0x16
 * (IRP_MJ_POWER) and the stack-location fields read are 0x10/0x18, which are
 * Parameters.Power.Type / .State. This file implements the power reading.
 */
static VOID
CdApplyPowerState(_In_ PCD_EXTENSION Ext, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    SYSTEM_POWER_STATE state;

    if (stack->Parameters.Power.Type != SystemPowerState) {
        return;
    }

    state = stack->Parameters.Power.State.SystemState;
    switch (state) {
    case PowerSystemWorking:
        Ext->List.Enabled = TRUE;
        CdEnableAll(&Ext->List, TRUE);
        break;
    case PowerSystemSleeping1:
    case PowerSystemSleeping2:
    case PowerSystemSleeping3:
    case PowerSystemHibernate:
    case PowerSystemShutdown:
        Ext->List.Enabled = FALSE;
        CdEnableAll(&Ext->List, FALSE);
        break;
    default:
        break;                            /* state 0 and states above S5 */
    }
}

static NTSTATUS NTAPI
CdPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PCD_EXTENSION ext = (PCD_EXTENSION)DeviceObject->DeviceExtension;

    CdApplyPowerState(ext, Irp);

    /* Observed 0x1073-0x1081: CurrentLocation++, CurrentStackLocation += 0x48,
     * then WdfDeviceWdmDispatchPreprocessedIrp. */
    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* Control interface                                                   */
/* ------------------------------------------------------------------ */

/* Real callback 0x1bc0: find the entry whose enumeration index matches and
 * overwrite its Skip byte. Two earlier slots are bare `xor eax,eax; ret`
 * stubs (0x2180) and return FALSE. */
static BOOLEAN NTAPI
CdInterfaceSetIndexState(_In_ PVOID Context, _In_ PCD_INDEX_STATE State)
{
    PCD_EXTENSION ext = (PCD_EXTENSION)Context;
    ULONG i;

    for (i = 0; i < ext->List.Count; i++) {
        PCD_DEVICE_ENTRY entry = &ext->List.Entries[i];

        if (entry->Index == State->Index) {
            entry->Skip = State->Skip ? 1 : 0;
            return TRUE;
        }
    }
    return FALSE;
}

static VOID NTAPI
CdInterfaceReference(_In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

static VOID NTAPI
CdInterfaceDereference(_In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

/* ------------------------------------------------------------------ */
/* PNP                                                                */
/* ------------------------------------------------------------------ */

/* PrepareHardware (0x8380 -> 0x9b3c). */
static NTSTATUS
CdPrepareHardware(_In_ PCD_EXTENSION Ext)
{
    ULONG count;
    NTSTATUS status;

    count = CdCountChildren(Ext);
    Ext->List.Count = count;
    if (count == 0) {
        return STATUS_UNSUCCESSFUL;       /* observed 0x9bef */
    }

    Ext->List.Entries = (PCD_DEVICE_ENTRY)ExAllocatePool2(
        POOL_FLAG_PAGED, (SIZE_T)count * CD_ENTRY_SIZE, CD_POOL_TAG);
    if (Ext->List.Entries == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;   /* observed 0xc000009a */
    }
    RtlZeroMemory(Ext->List.Entries, (SIZE_T)count * CD_ENTRY_SIZE);

    CdFillEntries(Ext);

    status = CdParseEventNames(Ext);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = CdMatchDevices(Ext);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    return CdRegisterEvents(Ext);
}

/* ReleaseHardware (0x83e0): free the entry table and the parsed value list,
 * both paged 'GEDx' (context slots +0x10 and +0x20). The per-entry objects are
 * owned by KMDF in the original and die with the device; here they are
 * released explicitly. */
static VOID
CdReleaseHardware(_In_ PCD_EXTENSION Ext)
{
    if (Ext->List.Entries != NULL) {
        ULONG i;

        for (i = 0; i < Ext->List.Count; i++) {
            if (Ext->List.Entries[i].Target != NULL) {
                ExFreePoolWithTag(Ext->List.Entries[i].Target, CD_POOL_TAG);
                Ext->List.Entries[i].Target = NULL;
            }
        }
        ExFreePoolWithTag(Ext->List.Entries, CD_POOL_TAG);
        Ext->List.Entries = NULL;
        Ext->List.Count = 0;
    }
    if (Ext->EventValues != NULL) {
        ExFreePoolWithTag(Ext->EventValues, CD_POOL_TAG);
        Ext->EventValues = NULL;
        Ext->EventCountL = 0;
        Ext->EventCountE = 0;
    }
}

static NTSTATUS NTAPI
CdQueryInterface(_In_ PCD_EXTENSION Ext, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    PINTERFACE iface = (PINTERFACE)stack->Parameters.QueryInterface.Interface;
    USHORT size = stack->Parameters.QueryInterface.Size;
    const GUID *guid = stack->Parameters.QueryInterface.InterfaceType;

    if (iface == NULL || guid == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!IsEqualGUID(guid, &CdInterfaceGuid)) {
        return STATUS_NOT_SUPPORTED;
    }
    if (size < sizeof(CD_CONTROL_INTERFACE)) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(iface, size);
    g_ControlInterface.Size = sizeof(CD_CONTROL_INTERFACE);
    g_ControlInterface.Version = 1;
    g_ControlInterface.Context = Ext;
    g_ControlInterface.InterfaceReference = CdInterfaceReference;
    g_ControlInterface.InterfaceDereference = CdInterfaceDereference;
    g_ControlInterface.SetIndexState = CdInterfaceSetIndexState;
    RtlCopyMemory(iface, &g_ControlInterface, sizeof(CD_CONTROL_INTERFACE));
    iface->InterfaceReference = CdInterfaceReference;
    iface->InterfaceDereference = CdInterfaceDereference;

    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
CdPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PCD_EXTENSION ext = (PCD_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    switch (stack->MinorFunction) {
    case IRP_MN_QUERY_INTERFACE:
        return CdComplete(Irp, CdQueryInterface(ext, Irp), 0);

    case IRP_MN_START_DEVICE:
        /* The PDO has already been started by the ACPI bus; the observable
         * work happens in the power / prepare path. */
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);

    case IRP_MN_REMOVE_DEVICE:
        CdReleaseHardware(ext);
        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        RtlFreeUnicodeString(&ext->InterfaceName);
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->Self);
        return status;

    default:
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);
    }
}

/* ------------------------------------------------------------------ */
/* AddDevice / DriverEntry                                             */
/* ------------------------------------------------------------------ */

/*
 * EvtDriverDeviceAdd (0x8170), in order:
 *   1. PnP-power callbacks {Size 0x90, PrepareHardware 0x8380,
 *      ReleaseHardware 0x83e0}
 *   2. WdmIrpPreprocessCallback(IRP_MJ_POWER = 0x16, 0x1020)
 *   3. WdfDeviceCreate
 *   4. context slot 0 = device; 0x9da4 registers the control interface
 * The WDM equivalent creates the FDO, attaches it, publishes the device
 * interface and runs PrepareHardware.
 */
static NTSTATUS NTAPI
CdAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT device = NULL;
    PCD_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(CD_EXTENSION), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PCD_EXTENSION)device->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self = device;

    ext->LowerDevice = IoAttachDeviceToDeviceStack(device, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(device);
        return STATUS_NO_SUCH_DEVICE;
    }

    status = IoRegisterDeviceInterface(PhysicalDeviceObject, &CdInterfaceGuid,
                                       NULL, &ext->InterfaceName);
    if (!NT_SUCCESS(status)) {
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(device);
        return status;
    }
    IoSetDeviceInterfaceState(&ext->InterfaceName, TRUE);

    /* GAP: the original derives the child collection from the KMDF device
     * model (two WdfCollection objects). In WDM the equivalent set is known
     * only to the ACPI enumerator, so the descriptor array stays empty here;
     * the ordering/filtering rules above are the recovered contract. */
    ext->Children = NULL;
    ext->ChildCount = 0;
    ext->AllowUnmatched = 0;

    status = CdPrepareHardware(ext);
    if (!NT_SUCCESS(status)) {
        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        RtlFreeUnicodeString(&ext->InterfaceName);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(device);
        return status;
    }

    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
CdCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return CdComplete(Irp, STATUS_SUCCESS, 0);
}

static VOID NTAPI
CdUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    /* Observed 0x8010: Wil feature-provider and WPP teardown only. The WDM
     * form keeps no global state beyond the control interface template. */
    UNREFERENCED_PARAMETER(DriverObject);
    RtlZeroMemory(&g_ControlInterface, sizeof(g_ControlInterface));
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->DriverUnload = CdUnload;
    DriverObject->DriverExtension->AddDevice = CdAddDevice;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CdCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CdCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = CdCreateClose;
    DriverObject->MajorFunction[IRP_MJ_PNP] = CdPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = CdPowerDispatch;

    return STATUS_SUCCESS;
}

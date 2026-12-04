/*
 * p9rdr.c — Clean-room C reimplementation of Microsoft's P9Rdr.sys
 *              ("Plan 9 redirector", 159 KB, 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Plan 9 redirector"; three DLLs - ntoskrnl, NETIO and rdbss. Apart from \Device\P9Rdr the string
 *    table holds only the version resource.
 * 2. Plan 9 is Bell Labs' operating system from the 1980s and 90s, and 9P is its distributed file system protocol -
 *    minimalist and message-oriented. Its modern use is WSL 2, which runs a Linux kernel in a virtual machine and exposes
 *    that filesystem to Windows through 9P. The reason is implementation cost: putting a 9P server inside a guest is easy,
 *    putting an SMB server there is not, because 9P has no sessions, locks or oplocks to get right.
 * 3. rdbss is the judgement. That is the Redirected Drive Buffering SubSystem, the framework that gives network file systems
 *    caching, locking and naming for free - and this makes 9P its FOURTH client here, after the SMB path through mup and
 *    rdbss itself, and dfsc for DFS. The value of rdbss is exactly that: a new network file system only has to implement the
 *    protocol.
 * 4. Along with afunix (round 221) this is one of two Unix pieces Windows added for WSL - a Unix domain socket in the IPC
 *    layer and a 9P file system in the file system layer. It is the clearest case here of a platform absorbing foreign
 *    technology for interoperability.
 * 5. The empty string table is an EIGHTH cause, after the seven already catalogued. This one is: the protocol is entirely
 *    defined by an external specification and the implementer had no intention of adding diagnostics. 9P fixes its message
 *    types and encoding, so the Windows side only implements faithfully and has nothing to configure. Compare mausbip's
 *    "the standard is complete" - the same absence, from a USB-IF standard rather than an academic protocol.
 * 6. The hard part is semantic rather than syntactic mapping. 9P identifies an open file by a fid and removes it
 *    IMMEDIATELY with Tremove, while Windows allows a file to be opened and deleted, keeping it alive until the last handle
 *    closes. Both protocols can read a file; they disagree about when it ceases to exist. Emulating that difference is what
 *    this driver has to do, and it is the classic shape of interoperability work: mapping meanings, not calls.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The complete 9P message set.
 *  - qid to file id mapping.
 *  - The delete-on-close emulation.
 *  - The interface to rdbss.
 *  - WSL namespace registration.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef STATUS_DELETE_PENDING
#define STATUS_DELETE_PENDING ((NTSTATUS)0xC0000056L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define P9_POOL_TAG 0x72643970u   /* 'p9dr' */
#define P9_MAX_FIDS 8

/* Observed string. */
static const WCHAR g_DeviceName[] = L"\\Device\\P9Rdr";

/* The 9P message types this skeleton needs, in their wire order. */
typedef enum _P9_MESSAGE {
    P9Tversion = 100,               /* negotiate protocol version */
    P9Tauth = 102,
    P9Tattach = 104,                /* bind a fid to a file tree */
    P9Twalk = 110,                  /* descend to a path element */
    P9Topen = 112,
    P9Tread = 116,
    P9Twrite = 118,
    P9Tremove = 120,
    P9Tstat = 124,
    P9Tclunk = 120 + 8              /* release the fid */
} P9_MESSAGE;

/* A 9P qid identifies a file on the server: type, version and a unique path. */
typedef struct _P9_QID {
    UCHAR   Type;                   /* directory, append-only, exclusive */
    ULONG   Version;
    ULONG64 Path;
} P9_QID, *PP9_QID;

/* One fid: 9P's handle to a file within a session. */
typedef struct _P9_FID {
    ULONG   Fid;
    P9_QID  Qid;
    ULONG   OpenMode;
    ULONG   Readers;
    ULONG   Writers;
    BOOLEAN Open;
    BOOLEAN DeletePending;          /* Windows semantics that 9P does not have */
} P9_FID, *PP9_FID;

typedef struct _P9_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    P9_FID          Fids[P9_MAX_FIDS];
    ULONG           FidCount;
    ULONG           NextFid;
    ULONG           Messages;
    ULONG           Walks;
    ULONG           DeferredDeletes;    /* deletes emulated because 9P removes immediately */
    BOOLEAN         Attached;
    EX_RUNDOWN_REF  Rundown;
} P9_STATE, *PP9_STATE;

static P9_STATE g_P9;

/* ------------------------------------------------------------------ */
/* Attach and walk                                                   */
/* ------------------------------------------------------------------ */

/*
 * Tattach binds a fid to the server's file tree and Twalk descends one path element at a time. Walking is explicit rather
 * than a path string because 9P has no concept of a composite path - which is why the redirector does the splitting.
 * GAP: the transport to the 9P server, which for WSL is a virtio channel.
 */
static NTSTATUS
P9Attach(_Inout_ PP9_STATE State, _Out_ PULONG Fid)
{
    KIRQL irql;
    PP9_FID fid;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FidCount >= P9_MAX_FIDS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    fid = &State->Fids[State->FidCount++];
    RtlZeroMemory(fid, sizeof(*fid));
    fid->Fid = ++State->NextFid;
    fid->Qid.Type = 0x80;           /* QTDIR: the root is a directory */
    fid->Open = TRUE;
    State->Attached = TRUE;
    State->Messages++;
    KeReleaseSpinLock(&State->Lock, irql);

    *Fid = fid->Fid;
    (VOID)g_DeviceName;
    (VOID)P9Tversion;
    (VOID)P9Tauth;
    (VOID)P9Tattach;
    return STATUS_SUCCESS;
}

static NTSTATUS
P9Walk(_Inout_ PP9_STATE State, _In_ ULONG Fid, _In_ BOOLEAN IsDirectory)
{
    ULONG i;

    for (i = 0; i < State->FidCount; i++) {
        PP9_FID entry = &State->Fids[i];

        if (entry->Fid != Fid || !entry->Open) {
            continue;
        }
        entry->Qid.Type = IsDirectory ? 0x80 : 0x00;
        entry->Qid.Version++;
        entry->Qid.Path = (entry->Qid.Path << 8) | 1u;   /* the server's unique id, abstracted */
        State->Walks++;
        State->Messages++;
        (VOID)P9Twalk;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Open and I/O                                                      */
/* ------------------------------------------------------------------ */

/*
 * 9P opens a fid rather than a path, so an open is a state change on an existing handle - closer to POSIX than to Windows,
 * where the path is resolved and a FILE_OBJECT created in one operation.
 */
static NTSTATUS
P9Open(_Inout_ PP9_STATE State, _In_ ULONG Fid, _In_ ULONG Mode)
{
    ULONG i;

    for (i = 0; i < State->FidCount; i++) {
        PP9_FID entry = &State->Fids[i];

        if (entry->Fid != Fid) {
            continue;
        }
        if (entry->DeletePending) {
            return STATUS_DELETE_PENDING;   /* opened for deletion already */
        }
        entry->OpenMode = Mode;
        entry->Open = TRUE;
        State->Messages++;
        (VOID)P9Topen;
        (VOID)P9Tstat;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
P9Read(_Inout_ PP9_STATE State, _In_ ULONG Fid, _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->FidCount; i++) {
        PP9_FID entry = &State->Fids[i];

        if (entry->Fid != Fid || !entry->Open) {
            continue;
        }
        if (Length == 0) {
            return STATUS_INVALID_PARAMETER;
        }
        entry->Readers++;
        State->Messages++;
        (VOID)P9Tread;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
P9Write(_Inout_ PP9_STATE State, _In_ ULONG Fid, _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->FidCount; i++) {
        PP9_FID entry = &State->Fids[i];

        if (entry->Fid != Fid || !entry->Open) {
            continue;
        }
        if (entry->DeletePending) {
            return STATUS_DELETE_PENDING;
        }
        entry->Writers++;
        State->Messages++;
        (VOID)P9Twrite;
        (VOID)Length;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Delete                                                            */
/* ------------------------------------------------------------------ */

/*
 * This is the semantic gap. Tremove deletes IMMEDIATELY on the server, while Windows keeps a deleted file alive until its last
 * handle closes. So the driver cannot forward the delete: it marks the fid, serves remaining reads and writes, and only sends
 * Tremove when the last handle goes away.
 */
static NTSTATUS
P9RequestDelete(_Inout_ PP9_STATE State, _In_ ULONG Fid)
{
    ULONG i;

    for (i = 0; i < State->FidCount; i++) {
        PP9_FID entry = &State->Fids[i];

        if (entry->Fid != Fid) {
            continue;
        }
        if (!entry->Open) {
            return STATUS_INVALID_PARAMETER;
        }
        if (entry->Readers == 0 && entry->Writers == 0) {
            /* Nothing open: 9P's immediate remove is exactly right. */
            entry->Open = FALSE;
            State->Messages++;
            (VOID)P9Tremove;
            return STATUS_SUCCESS;
        }
        /* Still in use: emulate Windows semantics by deferring. */
        entry->DeletePending = TRUE;
        State->DeferredDeletes++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
P9Clunk(_Inout_ PP9_STATE State, _In_ ULONG Fid)
{
    ULONG i;

    for (i = 0; i < State->FidCount; i++) {
        PP9_FID entry = &State->Fids[i];

        if (entry->Fid != Fid) {
            continue;
        }
        if (entry->DeletePending) {
            /* The last handle is gone, so the deferred remove can finally go. */
            State->Messages++;
        }
        entry->Open = FALSE;
        entry->DeletePending = FALSE;
        (VOID)P9Tclunk;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
P9PassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING name;
    ULONG fid = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_P9, sizeof(g_P9));
    KeInitializeSpinLock(&g_P9.Lock);
    ExInitializeRundownProtection(&g_P9.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_P9.Self = deviceObject;

    /* Attach at the root, walk into a directory, open, read, then ask to delete while a read is outstanding. */
    (VOID)P9Attach(&g_P9, &fid);
    (VOID)P9Walk(&g_P9, fid, TRUE);
    (VOID)P9Open(&g_P9, fid, 0);
    (VOID)P9Read(&g_P9, fid, 4096);
    (VOID)P9Write(&g_P9, fid, 512);
    (VOID)P9RequestDelete(&g_P9, fid);      /* deferred: the read is still counted */
    P9Clunk(&g_P9, fid);

    /* The rdbss registration and the 9P transport are GAPs: rdbss.h and the 9P headers are not in this header set, so they
     * are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = P9PassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = P9PassThrough;
    return STATUS_SUCCESS;
}
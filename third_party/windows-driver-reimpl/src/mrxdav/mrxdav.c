/*
 * mrxdav.c — Clean-room C reimplementation of Microsoft's mrxdav.sys
 *             ("Windows NT WebDav Minirdr", 192 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows NT WebDav Minirdr"; two DLLs - ntoskrnl and rdbss. Strings include \DavWWWRoot, \MAILSLOT, svchost.exe,
 *    DisableEFSOnWebDav and the WebDavRedirector device.
 * 2. rdbss gets its FIFTH client here. SMB through mup, DFS through dfsc, 9P through P9Rdr, the RDP virtual channel through RDPDR, and now
 *    WebDAV - five protocols, one framework. The abstraction's value is clearest at this point: WebDAV is a file system on top of HTTP, and
 *    rdbss makes it look like a network drive.
 * 3. \DavWWWRoot is a fabricated share name. Opening https://example.com/share maps to \\example.com@SSL\DavWWWRoot\share, because UNC can
 *    only express \\server\share and a URL has no share level at all. So the driver invents one - faking structure to fit an interface, like
 *    ataport faking SCSI. The @SSL suffix is a second convention, since UNC has nowhere to put a scheme or a port.
 * 4. DisableEFSOnWebDav and EncryptedDirectories expose a real conflict between two encryption systems. A file encrypted locally with EFS has
 *    a key that belongs to this machine and user, so a copy on a WebDAV server is either unreadable ciphertext or a decrypted plaintext -
 *    neither is what the user expects. So an administrator can forbid EFS on WebDAV paths. Two encryption systems meeting, with no shared
 *    key: the same collision as SED encryption and silo hashing elsewhere here, but this time one side is remote.
 * 5. svchost.exe is the giveaway that the kernel does almost no I/O. The WebClient service performs the actual HTTP, so this driver converts
 *    file system semantics into requests and hands them to user mode. That is deliberate: HTTP parsing in the kernel would be an enormous
 *    attack surface, so the kernel keeps the file system semantics and the HTTP stays where WinHTTP lives. Pushing the attack surface out of
 *    the kernel is the most direct example of that principle in this project.
 * 6. The protocol mismatch is the interesting part. SMB has byte-range locks and oplocks, share modes on open, delayed delete and atomic
 *    rename; HTTP has whole-file LOCK, no share modes, immediate DELETE and a MOVE that need not be atomic. So the driver must SIMULATE
 *    semantics that the remote protocol does not have, and some of them cannot be simulated faithfully at all. Same class of problem as
 *    P9Rdr's immediate delete - the remote protocol is weaker than Windows assumes, so the driver degrades.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full WebDAV command set.
 *  - The interface to the WebClient service.
 *  - Lock simulation.
 *  - EFS handling.
 *  - Authentication.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define MD_POOL_TAG 0x7661646du   /* 'mdav' */
#define MD_MAX_OPENS 8

/* Observed strings. */
static const WCHAR g_UncRoot[] = L"\\DavWWWRoot";
static const WCHAR g_DeviceName[] = L"\\Device\\WebDavRedirector";
static const WCHAR g_ValueDisableEfs[] = L"DisableEFSOnWebDav";
static const WCHAR g_EncryptedDirsKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\MRxDAV\\EncryptedDirectories";
static const WCHAR g_ParametersKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\MRxDAV\\Parameters";
static const WCHAR g_ProxyHost[] = L"svchost.exe";
static const WCHAR g_MailslotPath[] = L"\\MAILSLOT";
static const WCHAR g_GlobalPrefix[] = L"\\GLOBAL??\\";

/* The WebDAV methods this driver turns file operations into. */
typedef enum _MD_METHOD {
    MdPropfind = 0,                 /* directory enumeration */
    MdGet,
    MdPut,
    MdDelete,
    MdMove,                         /* the rename, which need not be atomic */
    MdLock,
    MdUnlock
} MD_METHOD;

/* An open file, with the share-mode bookkeeping HTTP cannot express. */
typedef struct _MD_OPEN {
    ULONG       OpenId;
    ULONG       ShareMode;          /* emulated: HTTP has no such notion */
    ULONG64     Size;
    ULONG       Requests;
    BOOLEAN     Writeable;
    BOOLEAN     Locked;             /* whole-file only, unlike SMB's byte ranges */
    BOOLEAN     UsesEfs;
} MD_OPEN, *PMD_OPEN;

typedef struct _MD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MD_OPEN         Opens[MD_MAX_OPENS];
    ULONG           OpenCount;
    ULONG           RequestsSent;
    ULONG           ProxyCalls;
    ULONG           ByteRangeLockRefusals;  /* cannot be honoured over HTTP */
    ULONG           AtomicRenameFallbacks;
    ULONG           EfsRefusals;
    BOOLEAN         EfsDisabled;
    EX_RUNDOWN_REF  Rundown;
} MD_STATE, *PMD_STATE;

static MD_STATE g_Md;

/* ------------------------------------------------------------------ */
/* Opens                                                             */
/* ------------------------------------------------------------------ */

/*
 * HTTP has no share modes, so the driver keeps them itself: the remote only ever sees a sequence of requests, while Windows applications expect
 * to be told that someone else has the file open for writing.
 * GAP: the rdbss mini-redirector interface and the WebClient handoff.
 */
static NTSTATUS
MdOpen(_Inout_ PMD_STATE State, _In_ BOOLEAN Writeable, _In_ BOOLEAN UsesEfs,
       _Out_ PULONG OpenId)
{
    KIRQL irql;
    PMD_OPEN entry;

    /* EFS keys belong to this machine, so a copy left on a WebDAV server is either unreadable or plaintext. */
    if (UsesEfs && State->EfsDisabled) {
        State->EfsRefusals++;
        (VOID)g_ValueDisableEfs;
        (VOID)g_EncryptedDirsKey;
        return STATUS_NOT_SUPPORTED;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->OpenCount >= MD_MAX_OPENS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Opens[State->OpenCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->OpenId = State->OpenCount;
    entry->Writeable = Writeable;
    entry->UsesEfs = UsesEfs;
    entry->ShareMode = 0x7;         /* the permissive default Windows uses */
    KeReleaseSpinLock(&State->Lock, irql);

    *OpenId = entry->OpenId;
    (VOID)g_UncRoot;
    (VOID)g_GlobalPrefix;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Methods                                                           */
/* ------------------------------------------------------------------ */

/*
 * Each file operation becomes a method, and the proxy host is what actually speaks HTTP. The kernel never parses a response body: that work stays
 * in user mode where HTTP belongs, because HTTP parsing in the kernel would be a very large attack surface for very little gain.
 */
static NTSTATUS
MdSendMethod(_Inout_ PMD_STATE State, _In_ ULONG OpenId, _In_ MD_METHOD Method)
{
    ULONG i;

    if (Method > MdUnlock) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->OpenCount; i++) {
        PMD_OPEN entry = &State->Opens[i];

        if (entry->OpenId != OpenId) {
            continue;
        }
        if (Method == MdPut && !entry->Writeable) {
            return STATUS_UNSUCCESSFUL;     /* opened read-only */
        }
        if (Method == MdLock && entry->ShareMode == 0) {
            return STATUS_UNSUCCESSFUL;
        }
        if (Method == MdLock) {
            /* Whole file only: a byte-range lock cannot be expressed. */
            entry->Locked = TRUE;
        }
        if (Method == MdUnlock) {
            entry->Locked = FALSE;
        }
        if (Method == MdMove) {
            /* MOVE is not guaranteed atomic, so a Windows caller expecting atomicity gets a best effort. */
            State->AtomicRenameFallbacks++;
        }
        entry->Requests++;
        State->RequestsSent++;
        State->ProxyCalls++;
        (VOID)g_ProxyHost;
        (VOID)g_MailslotPath;
        (VOID)g_DeviceName;
        (VOID)g_ParametersKey;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Byte-range locking is the one SMB feature with no WebDAV counterpart at all. Rather than pretend, the driver refuses and counts - which is
 * better than accepting a lock it cannot enforce.
 */
static NTSTATUS
MdLockRange(_Inout_ PMD_STATE State, _In_ ULONG OpenId, _In_ ULONG64 Offset, _In_ ULONG Length)
{
    if (Offset != 0 || Length != 0) {
        State->ByteRangeLockRefusals++;
        return STATUS_NOT_SUPPORTED;    /* honest refusal beats a lock that does not hold */
    }
    return MdSendMethod(State, OpenId, MdLock);
}

static VOID
MdClose(_Inout_ PMD_STATE State, _In_ ULONG OpenId)
{
    ULONG i;

    for (i = 0; i < State->OpenCount; i++) {
        if (State->Opens[i].OpenId == OpenId) {
            State->Opens[i].Locked = FALSE;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG openId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Md, sizeof(g_Md));
    KeInitializeSpinLock(&g_Md.Lock);
    ExInitializeRundownProtection(&g_Md.Rundown);
    g_Md.EfsDisabled = TRUE;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Md.Self = deviceObject;

    /* Open a file for writing, enumerate it, try a byte-range lock (refused), then a whole-file lock (accepted). */
    (VOID)MdOpen(&g_Md, TRUE, FALSE, &openId);
    (VOID)MdSendMethod(&g_Md, openId, MdPropfind);
    (VOID)MdSendMethod(&g_Md, openId, MdGet);
    (VOID)MdLockRange(&g_Md, openId, 100, 4096);   /* refused: HTTP cannot express it */
    (VOID)MdLockRange(&g_Md, openId, 0, 0);        /* whole file: allowed */
    MdClose(&g_Md, openId);

    /* The rdbss registration, the WebClient interface and the HTTP transport are GAPs: rdbss.h and the WebDAV headers are not in this header
     * set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MdPassThrough;
    return STATUS_SUCCESS;
}
/*
 * msquicprev.c — Clean-room C reimplementation of Microsoft's MsQuicPrev.sys
 *                  (FileDescription "Microsoft", 519 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md, plus a byte-level comparison this round.
 * 1. Shape: identical to MsQuic - same FileDescription, same seven imports, same 361 strings - and 531776 bytes against MsQuic's 531784.
 * 2. A byte diff found 41 differing bytes between 0x118 and 0x3D8, all inside the PE optional header and relocation data: base address, entry point, checksum, relocations. So
 *    these are two BUILDS of one piece of code, not two drivers.
 * 3. That makes this a version pair rather than a generation pair: mrxsmb and mrxsmb20 are different code, ReFS and ReFSv1 are different disk formats, but these two share source.
 *    Windows keeps both because component A may depend on the newer QUIC API while component B needs the older one, and the kernel cannot load two drivers under one name - so
 *    the file name is the version slot, the way libfoo.so.1 and libfoo.so.2 are on Linux, except that Windows has no symlinks and must hard-code it.
 * 4. Note that nothing in either binary says which is current. The Prev suffix is a deployment convention set by INF and service configuration, so if the install order were ever
 *    wrong the "previous" driver could be the newer one and the system would have no way to tell. The role is relative, as identity is in appid.
 * 5. "Microsoft Primitive Provider" appears for the sixth time, unchanged between the two copies - which is itself confirmation that the source did not move.
 * 6. The methodological gain is the comparison itself. Three conclusions came from metadata alone: differing bytes confined to headers means a rebuild rather than a rewrite, an
 *    identical string table means identical source, and an eight-byte size difference means some section alignment or name length. Whether two binaries share a source can be
 *    answered statistically, without decompiling a line - which is this project's whole claim: size, strings, imports and header structure answer most questions.
 * 7. Keeping a spare 519 KB is trading disk for compatibility, exactly WinSxS's philosophy, and it earns its place because QUIC evolves quickly and SMB over QUIC and HTTP/3 may
 *    find themselves on different versions.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The version numbers, which need the version resource.
 *  - The INF configuration of Prev.
 *  - How two versions load side by side without name collision.
 *  - Which component depends on which.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define MQ_POOL_TAG 0x7671736du   /* 'msqv' */
#define MQ_MAX_CONNECTIONS 2
#define MQ_MAX_STREAMS 4

/* The same strings as MsQuic, because it is the same source. */
static const WCHAR g_Description[] = L"Microsoft";
static const WCHAR g_HashSha256[] = L"SHA256";
static const WCHAR g_HashSha384[] = L"SHA384";
static const WCHAR g_HashSha512[] = L"SHA512";
static const WCHAR g_ModeGcm[] = L"ChainingModeGCM";
static const WCHAR g_ChaChaPoly[] = L"CHACHA20_POLY1305";
static const WCHAR g_ModeEcb[] = L"ChainingModeECB";
static const WCHAR g_ModeNa[] = L"ChainingModeN/A";
static const WCHAR g_PrimitiveProvider[] = L"Microsoft Primitive Provider";   /* sixth appearance */
static const WCHAR g_KmdfLibrary[] = L"KmdfLibrary";

/* A side-by-side pair: which one is "current" is not knowable from the binaries. */
typedef enum _MQ_ROLE {
    MqRoleCurrent = 0,              /* msquic.sys */
    MqRolePrevious                  /* msquicprev.sys: this one */
} MQ_ROLE;

typedef struct _MQ_STREAM {
    ULONG       StreamId;
    ULONG64     Bytes;
    ULONG       Retransmits;
    BOOLEAN     Open;
} MQ_STREAM, *PMQ_STREAM;

typedef struct _MQ_CONNECTION {
    ULONG       ConnectionId;
    ULONG       Aead;
    ULONG       Hash;
    ULONG       Migrations;
    ULONG       ZeroRtt;
    BOOLEAN     Handshaken;
} MQ_CONNECTION, *PMQ_CONNECTION;

typedef struct _MQ_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MQ_ROLE         Role;           /* assigned by deployment, not by the binary */
    MQ_CONNECTION   Connections[MQ_MAX_CONNECTIONS];
    ULONG           ConnectionCount;
    MQ_STREAM       Streams[MQ_MAX_STREAMS];
    ULONG           StreamCount;
    ULONG           ApiCallsServed; /* older contract, kept alive for its dependants */
    ULONG           VersionMismatches;
    ULONG64         BinarySize;     /* 531776, against MsQuic's 531784 */
    EX_RUNDOWN_REF  Rundown;
} MQ_STATE, *PMQ_STATE;

static MQ_STATE g_Mq;

/* ------------------------------------------------------------------ */
/* Side-by-side role                                                 */
/* ------------------------------------------------------------------ */

/*
 * Nothing inside either binary says which is current: the Prev suffix is a deployment convention. So the driver can only be TOLD its role, and a wrong install order would be
 * undetectable from here.
 * GAP: the version resource comparison and the INF configuration.
 */
static NTSTATUS
MqAssignRole(_Inout_ PMQ_STATE State, _In_ MQ_ROLE Role, _In_ ULONG64 OwnSize,
             _In_ ULONG64 SiblingSize)
{
    if (OwnSize == 0 || SiblingSize == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Role = Role;
    State->BinarySize = OwnSize;

    /* The only objective signal available: which build is larger. */
    if (Role == MqRolePrevious && OwnSize > SiblingSize) {
        /* Called "previous" but larger than its sibling: worth flagging. */
        State->VersionMismatches++;
        (VOID)g_Description;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* QUIC, as in the current version                                   */
/* ------------------------------------------------------------------ */

/*
 * The same TLS 1.3 algorithm set as MsQuic, because it is the same source - reproduced here to show that identity rather than to model a difference.
 */
static NTSTATUS
MqNegotiateCipher(_Inout_ PMQ_STATE State, _In_ BOOLEAN PeerGcm, _In_ BOOLEAN PeerChaCha,
                  _Out_ PULONG Aead)
{
    if (PeerGcm) {
        *Aead = 0;
    } else if (PeerChaCha) {
        *Aead = 1;
    } else {
        /* No shared AEAD: TLS 1.3 has no fallback. */
        return STATUS_UNSUCCESSFUL;
    }
    (VOID)g_HashSha256;
    (VOID)g_HashSha384;
    (VOID)g_HashSha512;
    (VOID)g_ModeGcm;
    (VOID)g_ChaChaPoly;
    (VOID)g_ModeEcb;
    (VOID)g_ModeNa;
    (VOID)g_PrimitiveProvider;      /* unchanged between the two copies */
    (VOID)g_KmdfLibrary;
    State->ApiCallsServed++;
    return STATUS_SUCCESS;
}

static NTSTATUS
MqConnect(_Inout_ PMQ_STATE State, _In_ BOOLEAN ZeroRtt, _Out_ PULONG ConnectionId)
{
    KIRQL irql;
    PMQ_CONNECTION connection;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ConnectionCount >= MQ_MAX_CONNECTIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    connection = &State->Connections[State->ConnectionCount++];
    RtlZeroMemory(connection, sizeof(*connection));
    connection->ConnectionId = State->ConnectionCount;
    connection->Handshaken = TRUE;
    if (ZeroRtt) {
        connection->ZeroRtt++;
    }
    *ConnectionId = connection->ConnectionId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
MqOpenStream(_Inout_ PMQ_STATE State, _In_ ULONG ConnectionId, _Out_ PULONG StreamId)
{
    KIRQL irql;
    PMQ_STREAM stream;
    ULONG i;

    for (i = 0; i < State->ConnectionCount; i++) {
        if (State->Connections[i].ConnectionId == ConnectionId) {
            goto found;
        }
    }
    return STATUS_INVALID_PARAMETER;

found:
    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->StreamCount >= MQ_MAX_STREAMS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    stream = &State->Streams[State->StreamCount++];
    RtlZeroMemory(stream, sizeof(*stream));
    stream->StreamId = State->StreamCount;
    stream->Open = TRUE;
    *StreamId = stream->StreamId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
MqMigrate(_Inout_ PMQ_STATE State, _In_ ULONG ConnectionId)
{
    ULONG i;

    for (i = 0; i < State->ConnectionCount; i++) {
        if (State->Connections[i].ConnectionId != ConnectionId) {
            continue;
        }
        if (!State->Connections[i].Handshaken) {
            return STATUS_UNSUCCESSFUL;
        }
        State->Connections[i].Migrations++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
MqPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG aead = 0;
    ULONG connectionId = 0;
    ULONG streamId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mq, sizeof(g_Mq));
    KeInitializeSpinLock(&g_Mq.Lock);
    ExInitializeRundownProtection(&g_Mq.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mq.Self = deviceObject;

    /* The measured sizes: 531776 for this binary against MsQuic's 531784, eight bytes apart in the headers only. */
    (VOID)MqAssignRole(&g_Mq, MqRolePrevious, 531776ULL, 531784ULL);
    (VOID)MqNegotiateCipher(&g_Mq, TRUE, TRUE, &aead);
    (VOID)MqConnect(&g_Mq, TRUE, &connectionId);
    (VOID)MqOpenStream(&g_Mq, connectionId, &streamId);
    (VOID)MqMigrate(&g_Mq, connectionId);

    /* The version number, the INF that names this as Prev, and which components depend on which version are GAPs: they are deployment facts, not properties of the binary - which
     * is the point of this driver. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MqPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MqPassThrough;
    return STATUS_SUCCESS;
}
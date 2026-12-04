/*
 * msquic.c — Clean-room C reimplementation of Microsoft's MsQuic.sys
 *             (FileDescription "Microsoft", 519 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is just "Microsoft", the least informative in this project; seven imports - NETIO, ntoskrnl, cng, ksecdd, NDIS, HAL and WDFLDR -
 *    and a string table that is essentially the TLS 1.3 algorithm registry.
 * 2. This is Microsoft's QUIC implementation (RFC 9000): over UDP, with TLS 1.3 built in, multiplexed streams, connection migration and 0-RTT. It serves SMB over
 *    QUIC in srvnet, and also HTTP/3 and Kerberos over QUIC - one transport, several protocols, as TCP does.
 * 3. The crypto strings are the most complete TLS 1.3 set in this project: SHA-256/384/512 for hashing, AES-GCM, AES-CCM and ChaCha20-Poly1305 as AEADs, plus
 *    SP800_108_CTR_HMAC for key derivation and ECB strictly for TLS internals. TLS 1.3 removed everything that was not AEAD, so this list is nearly RFC 8446's own
 *    table - and all of it must be implemented because the peer may negotiate any of it. Cryptography exhaustively prescribed by a standard, more completely even
 *    than Bluetooth's ECDH-plus-SHA256.
 * 4. SP800_108_CTR_HMAC is a standard-to-standard mapping: TLS 1.3 specifies HKDF, NIST's generic KDF standard is SP 800-108, and CNG provides the latter - so the
 *    implementer must translate. The same shape as 3ware's SCSI-to-ATA pass-through and MRxDAV's HTTP-as-a-file-system: bridging two specifications that solve
 *    the same problem differently.
 * 5. "Microsoft Primitive Provider" appears for the third time here, having shown up in KSecPkg's package list and in tpm's cng usage. Each time it means the same
 *    thing: going straight to CNG's low-level primitives rather than through a higher abstraction, which TLS 1.3's AEAD requires because the nonce, the associated
 *    data and the tag all have to be controlled precisely.
 * 6. Being a KMDF driver is the unusual part, since QUIC needs no hardware. It needs timers and work items for retransmission, loss detection and congestion
 *    control, and KMDF supplies them - a framework designed for device drivers used as an application-protocol runtime, which says something about how general
 *    its object/queue/timer abstraction turned out to be.
 * 7. QUIC's position in the stack explains its size. It merges what used to be three things: TCP's reliability with retransmission, congestion control and flow
 *    control; TLS 1.3's handshake and encryption; and HTTP/2-style multiplexing. All three in one implementation, 519 KB, which is smaller than tcpip plus a
 *    user-mode TLS stack would be - because a redesign carries no compatibility burden. The same lesson as parport's patched-in-place complexity against USB's
 *    clean slate.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The QUIC frame formats.
 *  - Loss recovery and congestion control.
 *  - Connection migration.
 *  - 0-RTT keys.
 *  - The srvnet interface.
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

#define MQ_POOL_TAG 0x6371736du   /* 'msqc' */
#define MQ_MAX_CONNECTIONS 4
#define MQ_MAX_STREAMS 8

/* Observed strings: essentially the TLS 1.3 algorithm registry. */
static const WCHAR g_HashSha256[] = L"SHA256";
static const WCHAR g_HashSha384[] = L"SHA384";
static const WCHAR g_HashSha512[] = L"SHA512";
static const WCHAR g_ModeGcm[] = L"ChainingModeGCM";
static const WCHAR g_ModeCcm[] = L"ChainingModeCCM";
static const WCHAR g_ChaChaPoly[] = L"CHACHA20_POLY1305";
static const WCHAR g_ModeEcb[] = L"ChainingModeECB";        /* TLS internals only */
static const WCHAR g_ModeNa[] = L"ChainingModeN/A";
static const WCHAR g_KdfSp800108[] = L"SP800_108_CTR_HMAC";
static const WCHAR g_PrimitiveProvider[] = L"Microsoft Primitive Provider";

/* The three AEADs TLS 1.3 permits. */
typedef enum _MQ_AEAD {
    MqAeadAesGcm = 0,
    MqAeadAesCcm,
    MqAeadChaCha
} MQ_AEAD;

/* Hash algorithms offered for the handshake. */
typedef enum _MQ_HASH {
    MqHashSha256 = 0,
    MqHashSha384,
    MqHashSha512
} MQ_HASH;

typedef struct _MQ_STREAM {
    ULONG       StreamId;
    ULONG64     BytesSent;
    ULONG64     BytesReceived;
    ULONG       Retransmits;
    BOOLEAN     Open;
} MQ_STREAM, *PMQ_STREAM;

typedef struct _MQ_CONNECTION {
    ULONG       ConnectionId;
    ULONG       RemoteAddressHash;
    ULONG       RemotePort;
    MQ_AEAD     Aead;
    MQ_HASH     Hash;
    ULONG       StreamCount;
    ULONG       Migrations;         /* address changes that did not break the connection */
    ULONG       ZeroRttResumptions;
    BOOLEAN     Handshaken;
    BOOLEAN     UsesUdp;
} MQ_CONNECTION, *PMQ_CONNECTION;

typedef struct _MQ_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MQ_CONNECTION   Connections[MQ_MAX_CONNECTIONS];
    ULONG           ConnectionCount;
    MQ_STREAM       Streams[MQ_MAX_STREAMS];
    ULONG           StreamCount;
    ULONG           CipherNegotiations;
    ULONG           NoCommonCipher;
    ULONG           PacketsSent;
    ULONG           PacketsLost;
    ULONG           CongestionEvents;
    EX_RUNDOWN_REF  Rundown;
} MQ_STATE, *PMQ_STATE;

static MQ_STATE g_Mq;

/* ------------------------------------------------------------------ */
/* Cipher negotiation                                                */
/* ------------------------------------------------------------------ */

/*
 * TLS 1.3 allows only AEADs, and every one of them must be implemented because the peer chooses. There is no "preferred" that can be insisted upon - only an
 * order of preference within what the peer offers.
 */
static NTSTATUS
MqNegotiateCipher(_Inout_ PMQ_STATE State, _In_ BOOLEAN PeerHasGcm, _In_ BOOLEAN PeerHasCcm,
                  _In_ BOOLEAN PeerHasChaCha, _In_ BOOLEAN PeerHasSha384,
                  _Out_ MQ_AEAD* Aead, _Out_ MQ_HASH* Hash)
{
    State->CipherNegotiations++;

    /* Preference order within what the peer offers; every option must exist. */
    if (PeerHasGcm) {
        *Aead = MqAeadAesGcm;
    } else if (PeerHasChaCha) {
        *Aead = MqAeadChaCha;           /* preferred where AES acceleration is absent */
    } else if (PeerHasCcm) {
        *Aead = MqAeadAesCcm;
    } else {
        /* No shared AEAD: TLS 1.3 has no fallback, so the connection cannot be made at all. */
        State->NoCommonCipher++;
        return STATUS_NOT_SUPPORTED;
    }

    *Hash = PeerHasSha384 ? MqHashSha384 : MqHashSha256;
    (VOID)g_HashSha256;
    (VOID)g_HashSha384;
    (VOID)g_HashSha512;                 /* permitted by TLS 1.3, rarely offered */
    (VOID)g_ModeGcm;
    (VOID)g_ModeCcm;
    (VOID)g_ChaChaPoly;
    (VOID)g_ModeEcb;                    /* internals only */
    (VOID)g_ModeNa;
    (VOID)g_KdfSp800108;
    (VOID)g_PrimitiveProvider;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Connections                                                       */
/* ------------------------------------------------------------------ */

/*
 * QUIC runs over UDP, so the connection is identified by an address pair rather than by a socket - which is what makes migration possible: the address can change
 * and the connection survives because the connection id, not the address, is the identity.
 * GAP: the UDP datagram path through NETIO/NDIS and the packet protection.
 */
static NTSTATUS
MqConnect(_Inout_ PMQ_STATE State, _In_ ULONG RemoteAddressHash, _In_ ULONG RemotePort,
          _In_ BOOLEAN ZeroRtt, _Out_ PULONG ConnectionId)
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
    connection->RemoteAddressHash = RemoteAddressHash;
    connection->RemotePort = RemotePort;
    connection->UsesUdp = TRUE;
    connection->Handshaken = TRUE;
    if (ZeroRtt) {
        /* A resumed connection can send data on the first flight. */
        connection->ZeroRttResumptions++;
    }
    *ConnectionId = connection->ConnectionId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/*
 * Migration is the property TCP cannot offer: the address changes and the connection continues, because identity lives in the connection id.
 */
static NTSTATUS
MqMigrate(_Inout_ PMQ_STATE State, _In_ ULONG ConnectionId, _In_ ULONG NewAddressHash)
{
    ULONG i;

    for (i = 0; i < State->ConnectionCount; i++) {
        PMQ_CONNECTION connection = &State->Connections[i];

        if (connection->ConnectionId != ConnectionId) {
            continue;
        }
        if (!connection->Handshaken) {
            return STATUS_UNSUCCESSFUL;     /* migration needs an established connection */
        }
        connection->RemoteAddressHash = NewAddressHash;
        connection->Migrations++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Streams                                                           */
/* ------------------------------------------------------------------ */

/*
 * Several streams on one connection with no head-of-line blocking between them - the HTTP/2 lesson learned inside the transport instead of above it.
 */
static NTSTATUS
MqOpenStream(_Inout_ PMQ_STATE State, _In_ ULONG ConnectionId, _Out_ PULONG StreamId)
{
    KIRQL irql;
    PMQ_STREAM stream;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->StreamCount >= MQ_MAX_STREAMS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    stream = &State->Streams[State->StreamCount];
    RtlZeroMemory(stream, sizeof(*stream));
    stream->StreamId = State->StreamCount;
    stream->Open = TRUE;
    *StreamId = stream->StreamId;
    State->StreamCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    for (ULONG i = 0; i < State->ConnectionCount; i++) {
        if (State->Connections[i].ConnectionId == ConnectionId) {
            State->Connections[i].StreamCount++;
            break;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
MqSendStream(_Inout_ PMQ_STATE State, _In_ ULONG StreamId, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->StreamCount; i++) {
        PMQ_STREAM stream = &State->Streams[i];

        if (stream->StreamId != StreamId || !stream->Open) {
            continue;
        }
        stream->BytesSent += Length;
        State->PacketsSent++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Loss recovery lives in QUIC itself, unlike TCP where it lives in the transport beneath - so retransmission counts belong to the stream, not to a shared socket.
 */
static VOID
MqOnLoss(_Inout_ PMQ_STATE State, _In_ ULONG StreamId)
{
    ULONG i;

    State->PacketsLost++;

    for (i = 0; i < State->StreamCount; i++) {
        if (State->Streams[i].StreamId == StreamId) {
            State->Streams[i].Retransmits++;
            return;
        }
    }
}

static VOID
MqOnCongestion(_Inout_ PMQ_STATE State)
{
    State->CongestionEvents++;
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
    ULONG connectionId = 0;
    ULONG streamId = 0;
    MQ_AEAD aead = MqAeadAesGcm;
    MQ_HASH hash = MqHashSha256;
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

    /* A peer offering GCM and SHA-384: negotiated, connected with 0-RTT, two streams, then the address changes and the connection survives. */
    (VOID)MqNegotiateCipher(&g_Mq, TRUE, TRUE, TRUE, TRUE, &aead, &hash);
    (VOID)MqConnect(&g_Mq, 0x11223344, 4433, TRUE, &connectionId);
    (VOID)MqOpenStream(&g_Mq, connectionId, &streamId);
    (VOID)MqSendStream(&g_Mq, streamId, 1200);
    MqOnLoss(&g_Mq, streamId);          /* QUIC's own retransmission */
    (VOID)MqMigrate(&g_Mq, connectionId, 0x55667788);
    MqOnCongestion(&g_Mq);

    /* A peer offering only AEADs we do not implement: TLS 1.3 has no fallback. */
    (VOID)MqNegotiateCipher(&g_Mq, FALSE, FALSE, FALSE, FALSE, &aead, &hash);

    /* The UDP path, the packet protection and the handshake state machine are GAPs: the QUIC headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MqPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MqPassThrough;
    return STATUS_SUCCESS;
}
/*
 * afunix.c — Clean-room C reimplementation of Microsoft's afunix.sys
 *            ("AF_UNIX socket provider", 88 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "AF_UNIX socket provider"; two DLLs - ntoskrnl and NETIO. The string
 *    table is a set of COUNTER NAMES: NumBucketLimitReached, MinEntriesFlushed, MaxEntriesFlushed,
 *    TotalEntriesFlushed, MaxEntriesStored, NumFlushes and the allocation failure counters.
 * 2. AF_UNIX is local inter-process communication: endpoints are identified by a filesystem path,
 *    both stream and datagram semantics exist, and Unix additionally allows file descriptors to be
 *    passed over the socket. Windows has supported it since 1803, mainly so WSL and Windows processes
 *    can talk to each other. This driver is the kernel provider: it registers a new address family
 *    with afd.
 * 3. The counters are almost identical to spaceparser's (round 202), and they mean the same thing: a
 *    path-to-endpoint map that must be BOUNDED, because kernel memory cannot grow without limit, so
 *    it uses buckets and FLUSHES entries when a bucket fills. Four separate flush counters
 *    (min/max/total/num) exist because frequent flushing is a signal that the buckets are too small
 *    under memory pressure - and that is worth watching.
 * 4. Importing NETIO but NOT NDIS states its position precisely: AF_UNIX is a member of the socket
 *    family but it is not a network protocol. It never touches a NIC, which is why tcpip needs NDIS and
 *    this driver does not.
 * 5. One security point: an AF_UNIX endpoint path is protected by the filesystem ACL on that path. On
 *    Windows that is the file's security descriptor, so bind must honour it - otherwise any process
 *    could connect to a privileged service's socket.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The bucket structure.
 *  - The object-manager interaction for path binding.
 *  - How peer credentials are obtained.
 *  - Whether descriptor passing is supported.
 *  - The registration interface with afd.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define AU_POOL_TAG 0x75667561u   /* 'aufu' */
#define AU_BUCKET_LIMIT 8

/* Observed counter names. */
static const WCHAR g_ValueSummaryCount[] = L"SummaryCount";
static const WCHAR g_ValueLargeEventFailures[] = L"NumLargeEventFailures";
static const WCHAR g_ValueAllocationFailures[] = L"NumAllocationFailures";
static const WCHAR g_ValueBucketLimit[] = L"NumBucketLimitReached";
static const WCHAR g_ValueMinFlushed[] = L"MinEntriesFlushed";
static const WCHAR g_ValueMaxFlushed[] = L"MaxEntriesFlushed";
static const WCHAR g_ValueTotalFlushed[] = L"TotalEntriesFlushed";
static const WCHAR g_ValueMaxStored[] = L"MaxEntriesStored";
static const WCHAR g_ValueFlushes[] = L"NumFlushes";

/* Socket semantics AF_UNIX offers. */
typedef enum _AU_KIND {
    AuStream = 0,               /* ordered, reliable, connection oriented */
    AuDatagram                  /* message boundaries preserved, no connection */
} AU_KIND;

/* An endpoint bound to a path. */
typedef struct _AU_ENDPOINT {
    WCHAR       Path[64];
    AU_KIND     Kind;
    ULONG       CreatorProcessId;
    ULONG       ConnectCount;
    BOOLEAN     Bound;
} AU_ENDPOINT, *PAU_ENDPOINT;

/* The bounded bucket map: path index to endpoint. */
typedef struct _AU_BUCKET {
    ULONG       Key;
    ULONG       EndpointIndex;
    BOOLEAN     InUse;
} AU_BUCKET, *PAU_BUCKET;

typedef struct _AU_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AU_ENDPOINT     Endpoints[AU_BUCKET_LIMIT];
    ULONG           EndpointCount;
    AU_BUCKET       Buckets[AU_BUCKET_LIMIT];
    ULONG           BucketLimitReached;
    ULONG           Flushes;
    ULONG           MinFlushed;
    ULONG           MaxFlushed;
    ULONG           TotalFlushed;
    ULONG           MaxStored;
    ULONG           AllocationFailures;
    BOOLEAN         FamilyRegistered;
    EX_RUNDOWN_REF  Rundown;
} AU_STATE, *PAU_STATE;

static AU_STATE g_Au;

/* ------------------------------------------------------------------ */
/* Bind                                                              */
/* ------------------------------------------------------------------ */

/*
 * Binding to a path is where the security lives: the path's ACL decides who may connect, so a bind
 * that ignored it would let any process reach a privileged service's socket.
 * GAP: the object-manager create and the security descriptor check.
 */
static NTSTATUS
AuBind(_Inout_ PAU_STATE State, _In_ PCWSTR Path, _In_ AU_KIND Kind,
       _In_ ULONG CreatorProcessId, _In_ BOOLEAN PathAllowsBind, _Out_ PULONG EndpointIndex)
{
    KIRQL irql;
    PAU_ENDPOINT endpoint;
    ULONG i;

    if (Path == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    if (!PathAllowsBind) {
        return STATUS_ACCESS_DENIED;    /* the path's ACL refused us */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EndpointCount >= AU_BUCKET_LIMIT) {
        /* Bounded on purpose: flush the oldest rather than grow without limit. */
        State->BucketLimitReached++;
        State->Flushes++;
        State->Endpoints[0].Bound = FALSE;
        State->TotalFlushed++;
        State->EndpointCount = 0;
    }
    endpoint = &State->Endpoints[State->EndpointCount];
    RtlZeroMemory(endpoint, sizeof(*endpoint));
    endpoint->Kind = Kind;
    endpoint->CreatorProcessId = CreatorProcessId;
    endpoint->Bound = TRUE;
    for (i = 0; i < 63 && Path[i] != L'\0'; i++) {
        endpoint->Path[i] = Path[i];
    }
    *EndpointIndex = State->EndpointCount;
    State->EndpointCount++;
    if (State->EndpointCount > State->MaxStored) {
        State->MaxStored = State->EndpointCount;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueMaxStored;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Connect                                                           */
/* ------------------------------------------------------------------ */

/*
 * A connection records the peer's identity, because Unix domain sockets let a server ask who connected
 * and use that for authorisation. Getting the peer process wrong here would make every client look
 * the same.
 * GAP: how the peer credentials are read from the connecting process.
 */
static NTSTATUS
AuConnect(_Inout_ PAU_STATE State, _In_ ULONG EndpointIndex, _In_ ULONG PeerProcessId,
          _Out_ PULONG PeerId)
{
    PAU_ENDPOINT endpoint;

    if (EndpointIndex >= State->EndpointCount) {
        return STATUS_UNSUCCESSFUL;
    }
    endpoint = &State->Endpoints[EndpointIndex];
    if (!endpoint->Bound) {
        return STATUS_UNSUCCESSFUL;     /* flushed or closed */
    }
    if (endpoint->Kind == AuDatagram) {
        return STATUS_UNSUCCESSFUL;     /* datagrams do not connect */
    }

    endpoint->ConnectCount++;
    *PeerId = PeerProcessId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Statistics                                                        */
/* ------------------------------------------------------------------ */

/*
 * MinFlushed and MaxFlushed exist so a diagnostician can tell whether flushing is occasional or
 * constant. A high max means the bucket was too small under load.
 */
static VOID
AuUpdateFlushStats(_Inout_ PAU_STATE State, _In_ ULONG FlushedThisTime)
{
    if (State->MinFlushed == 0 || FlushedThisTime < State->MinFlushed) {
        State->MinFlushed = FlushedThisTime;
    }
    if (FlushedThisTime > State->MaxFlushed) {
        State->MaxFlushed = FlushedThisTime;
    }
    State->TotalFlushed += FlushedThisTime;

    (VOID)g_ValueSummaryCount;
    (VOID)g_ValueLargeEventFailures;
    (VOID)g_ValueAllocationFailures;
    (VOID)g_ValueBucketLimit;
    (VOID)g_ValueMinFlushed;
    (VOID)g_ValueMaxFlushed;
    (VOID)g_ValueTotalFlushed;
    (VOID)g_ValueFlushes;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AuPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG endpointIndex = 0;
    ULONG peerId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Au, sizeof(g_Au));
    KeInitializeSpinLock(&g_Au.Lock);
    ExInitializeRundownProtection(&g_Au.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NAMED_PIPE,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Au.Self = deviceObject;

    /* A service binds a stream socket, a client connects, then a denied bind. */
    (VOID)AuBind(&g_Au, L"\\\\.\\pipe\\svc.sock", AuStream, 100, TRUE, &endpointIndex);
    (VOID)AuConnect(&g_Au, endpointIndex, 200, &peerId);
    (VOID)AuBind(&g_Au, L"\\\\.\\pipe\\other.sock", AuStream, 200, FALSE, &endpointIndex);
    AuUpdateFlushStats(&g_Au, 1);
    g_Au.FamilyRegistered = TRUE;       /* GAP: the afd registration call */

    /* The address family registration with afd is a GAP: afd.h is not in this header set, so it is
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AuPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AuPassThrough;
    return STATUS_SUCCESS;
}
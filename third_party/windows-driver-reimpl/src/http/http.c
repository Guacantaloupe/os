/*
 * http.c — Clean-room C reimplementation of Microsoft's http.sys
 *          ("HTTP Protocol Stack", 2143 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "HTTP Protocol Stack"; 2143 KB, the second largest kernel driver here, and six imports including ksecdd for TLS and fwpkclnt for
 *    the firewall. Strings are the URL prefix forms, SslBindingInfo and EnableHttp2Icw.
 * 2. This is an HTTP SERVER in the kernel, not a client: IIS, WCF, .NET's HttpListener, WinRM and UPnP all receive requests through it. It is the base for
 *    everything on Windows that serves HTTP without implementing TCP itself.
 * 3. The URL prefix forms are its central security concept. A process reserves a prefix and only it receives matching requests, and the three wildcards
 *    differ in privilege: "plus" matches every hostname and needs administrator rights because http://+:80/ would intercept all traffic to port 80,
 *    while "star" does the same without elevation. Namespace ownership, the same problem mup solves for UNC prefixes and FltMgr solves with altitude
 *    bands.
 * 4. ksecdd is imported because TLS runs in the KERNEL. The reason is the response cache: if TLS terminated in user mode, the cached content would be
 *    plaintext, so decryption has to happen in the layer that holds the data. The cost is that http.sys carries its own TLS stack rather than using
 *    schannel, which means it must defend itself - and it has had several serious vulnerabilities over the years.
 * 5. SslBindingInfo is SNI configuration: which certificate serves which hostname on which port, so one IP and port can host many HTTPS sites. It is what
 *    netsh http add sslcert writes.
 * 6. EnableHttp2Icw suggests HTTP/2 shipped behind a compatibility workaround, which is the familiar pattern of a new feature arriving with a switch
 *    because real deployments disagreed with the specification somewhere.
 * 7. The design question worth stating plainly is why HTTP belongs in the kernel at all. In favour: no user/kernel transitions, PORT SHARING that user
 *    mode cannot do, queuing when an application is busy, and kernel-side caching. Against: a crash is a bluescreen, both HTTP and TLS are enormously
 *    complex, and the history is not kind. Windows chose in favour and Linux chose against, running nginx and Apache in user mode with SO_REUSEPORT for
 *    the sharing. The same problem, two solutions, different trades - and this whole project is a record of Windows' side of such trades.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - HTTP/2 implementation.
 *  - The TLS stack.
 *  - URL routing and queues.
 *  - Cache policy.
 *  - The IIS interface.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define HT_POOL_TAG 0x70747468u   /* 'http' */
#define HT_MAX_RESERVATIONS 8
#define HT_MAX_CACHE 8

/* Observed strings. */
static const WCHAR g_SchemeHttp[] = L"http://";
static const WCHAR g_StrongWildcard[] = L"http://+:";
static const WCHAR g_StrongWildcardSsl[] = L"https://+:";
static const WCHAR g_WeakWildcard[] = L"http://*:";
static const WCHAR g_WeakWildcardSsl[] = L"https://*:";
static const WCHAR g_SslBindingKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Http\\Parameters\\SslBindingInfo";
static const WCHAR g_ValueHttp2Icw[] = L"EnableHttp2Icw";
static const WCHAR g_CacheFormat[] = L"CCS/%s:%d";
static const WCHAR g_NoChildren[] = L"no children";
static const WCHAR g_ServerSession[] = L"ServerSession";
static const WCHAR g_HostnamePort[] = L"HostnamePort";

/* How specific a reservation's hostname pattern is; privilege follows. */
typedef enum _HT_WILDCARD {
    HtWildcardNone = 0,             /* a concrete hostname */
    HtWildcardWeak,                 /* star: all hostnames, no elevation */
    HtWildcardStrong                /* plus: all hostnames, needs administrator */
} HT_WILDCARD;

/* One URL reservation owned by a process. */
typedef struct _HT_RESERVATION {
    ULONG       ReservationId;
    HT_WILDCARD Wildcard;
    ULONG       Port;
    ULONG64     OwnerLuid;          /* the process that reserved the prefix */
    ULONG       RequestsRouted;
    BOOLEAN     Ssl;
    BOOLEAN     Active;
} HT_RESERVATION, *PHT_RESERVATION;

/* A TLS binding: certificate for a hostname on a port (SNI). */
typedef struct _HT_SSL_BINDING {
    ULONG       BindingId;
    ULONG       Port;
    ULONG64     CertificateThumbprint;
    ULONG       Handshakes;
    BOOLEAN     Active;
} HT_SSL_BINDING, *PHT_SSL_BINDING;

typedef struct _HT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    HT_RESERVATION  Reservations[HT_MAX_RESERVATIONS];
    ULONG           ReservationCount;
    HT_SSL_BINDING  Bindings[HT_MAX_CACHE];
    ULONG           BindingCount;
    ULONG           RequestsReceived;
    ULONG           RequestsRouted;
    ULONG           NoReservationFound;
    ULONG           StrongWithoutPrivilege;   /* plus without administrator */
    ULONG           SslSessions;
    BOOLEAN         Http2Enabled;
    EX_RUNDOWN_REF  Rundown;
} HT_STATE, *PHT_STATE;

static HT_STATE g_Ht;

/* ------------------------------------------------------------------ */
/* Reservations                                                      */
/* ------------------------------------------------------------------ */

/*
 * Namespace ownership. A strong wildcard intercepts every hostname on the port, so it needs administrator rights; a weak wildcard does the same without
 * them; a concrete hostname needs nothing. Getting this wrong would let any process capture traffic intended for another.
 * GAP: the URL parsing and the security descriptor on the reservation.
 */
static NTSTATUS
HtReserve(_Inout_ PHT_STATE State, _In_ HT_WILDCARD Wildcard, _In_ ULONG Port,
          _In_ BOOLEAN Ssl, _In_ BOOLEAN CallerIsAdmin, _In_ ULONG64 OwnerLuid,
          _Out_ PULONG ReservationId)
{
    KIRQL irql;
    PHT_RESERVATION reservation;

    if (Port == 0 || Port > 65535) {
        return STATUS_INVALID_PARAMETER;
    }
    /* The privilege distinction is the security of the whole mechanism. */
    if (Wildcard == HtWildcardStrong && !CallerIsAdmin) {
        State->StrongWithoutPrivilege++;
        return STATUS_ACCESS_DENIED;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    /* An existing reservation on the same port and wildcard blocks a second one. */
    for (ULONG i = 0; i < State->ReservationCount; i++) {
        if (State->Reservations[i].Active &&
            State->Reservations[i].Port == Port &&
            State->Reservations[i].Wildcard == Wildcard) {
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_UNSUCCESSFUL;
        }
    }
    if (State->ReservationCount >= HT_MAX_RESERVATIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    reservation = &State->Reservations[State->ReservationCount++];
    RtlZeroMemory(reservation, sizeof(*reservation));
    reservation->ReservationId = State->ReservationCount;
    reservation->Wildcard = Wildcard;
    reservation->Port = Port;
    reservation->Ssl = Ssl;
    reservation->OwnerLuid = OwnerLuid;
    reservation->Active = TRUE;
    *ReservationId = reservation->ReservationId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_SchemeHttp;
    (VOID)g_StrongWildcard;
    (VOID)g_WeakWildcard;
    (VOID)(Ssl ? g_StrongWildcardSsl : g_SchemeHttp);
    (VOID)(Ssl ? g_WeakWildcardSsl : g_SchemeHttp);
    return STATUS_SUCCESS;
}

/*
 * Routing: the most specific reservation wins, which is why the wildcard level is compared rather than the first match taken. A request that matches
 * nothing is counted, because a silently dropped request looks like a network fault.
 */
static NTSTATUS
HtRoute(_Inout_ PHT_STATE State, _In_ ULONG Port, _In_ BOOLEAN HostnameKnown,
        _Out_ PULONG ReservationId)
{
    ULONG i;
    PHT_RESERVATION best = NULL;

    State->RequestsReceived++;

    for (i = 0; i < State->ReservationCount; i++) {
        PHT_RESERVATION reservation = &State->Reservations[i];

        if (!reservation->Active || reservation->Port != Port) {
            continue;
        }
        if (HostnameKnown && reservation->Wildcard != HtWildcardNone) {
            continue;                   /* a concrete hostname only matches concretely */
        }
        if (best == NULL || reservation->Wildcard < best->Wildcard) {
            best = reservation;         /* more specific wins */
        }
    }

    if (best == NULL) {
        State->NoReservationFound++;
        return STATUS_UNSUCCESSFUL;
    }
    best->RequestsRouted++;
    State->RequestsRouted++;
    *ReservationId = best->ReservationId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* TLS                                                               */
/* ------------------------------------------------------------------ */

/*
 * TLS runs here rather than in user mode because the response cache lives here and cached plaintext would defeat the point. That means this driver carries a
 * full TLS stack, with everything that implies for its own attack surface.
 */
static NTSTATUS
HtBindCertificate(_Inout_ PHT_STATE State, _In_ ULONG Port, _In_ ULONG64 Thumbprint,
                  _Out_ PULONG BindingId)
{
    KIRQL irql;
    PHT_SSL_BINDING binding;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->BindingCount >= HT_MAX_CACHE) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    binding = &State->Bindings[State->BindingCount++];
    RtlZeroMemory(binding, sizeof(*binding));
    binding->BindingId = State->BindingCount;
    binding->Port = Port;
    binding->CertificateThumbprint = Thumbprint;
    binding->Active = TRUE;
    *BindingId = binding->BindingId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_SslBindingKey;
    (VOID)g_HostnamePort;
    return STATUS_SUCCESS;
}

/*
 * SNI: the hostname in the handshake selects the certificate, so one address and port can serve many sites.
 */
static NTSTATUS
HtHandshake(_Inout_ PHT_STATE State, _In_ ULONG Port, _In_ ULONG64 SniHash,
            _Out_ PULONG64 Thumbprint)
{
    ULONG i;

    for (i = 0; i < State->BindingCount; i++) {
        PHT_SSL_BINDING binding = &State->Bindings[i];

        if (!binding->Active || binding->Port != Port) {
            continue;
        }
        binding->Handshakes++;
        State->SslSessions++;
        *Thumbprint = binding->CertificateThumbprint;
        (VOID)SniHash;
        (VOID)g_ServerSession;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;         /* no certificate bound: the handshake cannot proceed */
}

/* ------------------------------------------------------------------ */
/* Cache                                                             */
/* ------------------------------------------------------------------ */

typedef struct _HT_CACHE_ENTRY {
    ULONG       EntryId;
    ULONG       Hits;
    BOOLEAN     InUse;
} HT_CACHE_ENTRY, *PHT_CACHE_ENTRY;

static HT_CACHE_ENTRY g_Cache[HT_MAX_CACHE];

static NTSTATUS
HtCacheResponse(_Inout_ PHT_STATE State, _In_ ULONG UrlHash, _Out_ PULONG EntryId)
{
    ULONG i;

    for (i = 0; i < HT_MAX_CACHE; i++) {
        if (!g_Cache[i].InUse) {
            g_Cache[i].EntryId = UrlHash;
            g_Cache[i].InUse = TRUE;
            *EntryId = i;
            return STATUS_SUCCESS;
        }
    }
    /* Bounded: an overflowing cache serves fresh rather than growing forever. */
    for (i = 0; i < HT_MAX_CACHE; i++) {
        g_Cache[i].Hits = 0;
    }
    g_Cache[0].EntryId = UrlHash;
    g_Cache[0].InUse = TRUE;
    *EntryId = 0;
    (VOID)g_CacheFormat;
    (VOID)g_NoChildren;
    (VOID)g_ValueHttp2Icw;
    (VOID)State;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
HtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG reservationId = 0;
    ULONG bindingId = 0;
    ULONG64 thumbprint = 0;
    ULONG entryId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ht, sizeof(g_Ht));
    KeInitializeSpinLock(&g_Ht.Lock);
    ExInitializeRundownProtection(&g_Ht.Rundown);
    g_Ht.Http2Enabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ht.Self = deviceObject;

    /* A strong wildcard without admin is refused; a weak one succeeds; TLS binds a certificate and a handshake selects it. */
    (VOID)HtReserve(&g_Ht, HtWildcardStrong, 80, FALSE, FALSE, 0x1000, &reservationId);   /* denied */
    (VOID)HtReserve(&g_Ht, HtWildcardWeak, 80, FALSE, TRUE, 0x1000, &reservationId);
    (VOID)HtRoute(&g_Ht, 80, FALSE, &reservationId);
    (VOID)HtBindCertificate(&g_Ht, 443, 0xABCDEFULL, &bindingId);
    (VOID)HtHandshake(&g_Ht, 443, 0x1234, &thumbprint);
    (VOID)HtCacheResponse(&g_Ht, 0x5678, &entryId);

    /* The URL parsing, the TLS stack, the HTTP/2 engine and the NETIO interface are GAPs: the HTTP headers are not in this header set, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HtPassThrough;
    return STATUS_SUCCESS;
}
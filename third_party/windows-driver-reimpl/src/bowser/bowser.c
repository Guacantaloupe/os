/*
 * bowser.c — Clean-room C reimplementation of Microsoft's bowser.sys
 *             ("NT Lan Manager Datagram Receiver Driver", 168 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is "NT Lan Manager Datagram Receiver Driver", NOT anything about browsing, and only ntoskrnl
 *    is imported. The file NAME is the historical part: BOWSER was the browser service of MS-DOS and Windows 3.1, a pun on
 *    "browser", and the name carried into NT while the real mechanism is receiving NetBIOS datagrams.
 * 2. This is the third name-versus-description mismatch in this project, after hwpolicy (zero imports) and ndkping (an RDMA
 *    sample). The description is the truth; the name is sediment.
 * 3. The browser service itself is 1990s LAN Manager machinery: one machine per subnet is elected MASTER browser and keeps
 *    the list of machines and domains, backups replicate from it, potential browsers can stand for election, and the
 *    election ranks candidates by operating system class and uptime.
 * 4. MaximumBrowseEntries is a bound, and it has to be one: without a limit a single hostile machine could register itself
 *    a million times and exhaust the kernel - the same bounded-resource instinct as afunix's bucket map and spaceparser's
 *    table. RefuseReset is a defence: NetBIOS has a Reset broadcast that can wipe a peer's browse list, so this driver
 *    ignores it, and the parameter's very name admits the attack exists.
 * 5. The mechanism is obsolete in the way that matters: it discovers neighbours by BROADCAST, which modern networks -
 *    especially IPv6 and anything crossing a subnet - do not carry. Windows has shipped the service disabled by default
 *    since Vista, with WS-Discovery and Function Discovery taking over, and the driver remains only for compatibility with
 *    old networks. That is sediment again, like ndproxy's FRAMERELAY and serial.sys's 16550 - except bowser went further
 *    still and is not even enabled by default.
 * 6. MailslotDatagramThreshold introduces NetBIOS mailslots, the one-way broadcast IPC of that era - the first appearance in
 *    this project, and a useful counterpoint to afunix's connection-oriented local sockets.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full NetBIOS datagram format.
 *  - The election algorithm.
 *  - PnP event handling.
 *  - List replication.
 *  - The relationship to netbt and nbf.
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

#define BW_POOL_TAG 0x77736f62u   /* 'bosw' */
#define BW_MAX_ENTRIES 16          /* MaximumBrowseEntries: the list MUST be bounded */
#define BW_MIN_BROWSERS 1

/* Observed strings. */
static const WCHAR g_ValueFindMasterTimeout[] = L"BrowserFindMasterTimeout";
static const WCHAR g_ValueMinBrowsers[] = L"BrowserMinimumConfiguredBrowsers";
static const WCHAR g_ValueServerDeletion[] = L"BrowserServerDeletionThreshold";
static const WCHAR g_ValueDomainDeletion[] = L"BrowserDomainDeletionThreshold";
static const WCHAR g_ValueMaxEntries[] = L"MaximumBrowseEntries";
static const WCHAR g_ValueRefuseReset[] = L"RefuseReset";
static const WCHAR g_ValueMailslotThreshold[] = L"MailslotDatagramThreshold";
static const WCHAR g_ValueIrpStackSize[] = L"IrpStackSize";
static const WCHAR g_ValueEnablePnp[] = L"BowserEnablePnp";

/* A machine's role in the browse election, which is how the election ranks candidates. */
typedef enum _BW_ROLE {
    BwRoleNonBrowser = 0,
    BwRolePotential,
    BwRoleBackup,
    BwRoleMaster,
    BwRoleDomainMaster
} BW_ROLE;

typedef struct _BW_ENTRY {
    UCHAR       Name[16];           /* NetBIOS names are 16 bytes, always */
    ULONG       AddressV4;
    BW_ROLE     Role;
    ULONG64     LastSeenTick;
    BOOLEAN     IsDomain;
} BW_ENTRY, *PBW_ENTRY;

typedef struct _BW_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BW_ENTRY        Entries[BW_MAX_ENTRIES];
    ULONG           EntryCount;
    ULONG64         CurrentTick;
    ULONG           FindMasterTimeout;
    ULONG           MinConfiguredBrowsers;
    ULONG           ServerDeletionTicks;
    ULONG           DomainDeletionTicks;
    ULONG           MaxEntries;
    ULONG           MailslotThreshold;
    ULONG64         DatagramsReceived;
    ULONG           ResetsRefused;      /* the attack this driver declines to suffer */
    ULONG           ElectionsHeld;
    ULONG           Evictions;
    BOOLEAN         IsMaster;
    BOOLEAN         RefuseReset;
    EX_RUNDOWN_REF  Rundown;
} BW_STATE, *PBW_STATE;

static BW_STATE g_Bw;

/* ------------------------------------------------------------------ */
/* Datagrams                                                         */
/* ------------------------------------------------------------------ */

/*
 * Every datagram carries a 16-byte NetBIOS name, which is fixed by the protocol and not by us. A Reset datagram would wipe the
 * whole list, so it is ignored when RefuseReset is set - and the switch's name is an admission that the attack exists.
 * GAP: the datagram parse and the binding to UDP 138.
 */
static NTSTATUS
BwOnDatagram(_Inout_ PBW_STATE State, _In_reads_(16) const UCHAR *Name, _In_ ULONG AddressV4,
             _In_ BOOLEAN IsReset, _In_ ULONG Length)
{
    KIRQL irql;
    ULONG i;

    State->DatagramsReceived++;

    if (IsReset) {
        if (State->RefuseReset) {
            State->ResetsRefused++;
            (VOID)g_ValueRefuseReset;
            return STATUS_UNSUCCESSFUL;     /* a hostile peer does not get to clear our list */
        }
        State->EntryCount = 0;
        return STATUS_SUCCESS;
    }

    if (Name == NULL || Length == 0 || Length > State->MailslotThreshold) {
        /* Oversized datagrams are handled by the mailslot path, not here. */
        (VOID)g_ValueMailslotThreshold;
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);

    /* An existing machine is refreshed rather than duplicated. */
    for (i = 0; i < State->EntryCount; i++) {
        ULONG j;
        BOOLEAN same = TRUE;

        for (j = 0; j < 16; j++) {
            if (State->Entries[i].Name[j] != Name[j]) {
                same = FALSE;
                break;
            }
        }
        if (same && State->Entries[i].AddressV4 == AddressV4) {
            State->Entries[i].LastSeenTick = State->CurrentTick;
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_SUCCESS;
        }
    }

    if (State->EntryCount >= State->MaxEntries) {
        /* Bounded on purpose: one hostile machine must not be able to exhaust the kernel. */
        KeReleaseSpinLock(&State->Lock, irql);
        (VOID)g_ValueMaxEntries;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(State->Entries[State->EntryCount].Name, Name, 16);
    State->Entries[State->EntryCount].AddressV4 = AddressV4;
    State->Entries[State->EntryCount].Role = BwRolePotential;
    State->Entries[State->EntryCount].LastSeenTick = State->CurrentTick;
    State->EntryCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueIrpStackSize;
    (VOID)g_ValueMinBrowsers;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Ageing                                                            */
/* ------------------------------------------------------------------ */

/*
 * Entries expire: servers disappear and domains dissolve, and a list that never forgets would fill with ghosts and then hit its
 * own limit. Servers and domains get separate thresholds because domains outlive individual servers.
 */
static VOID
BwTick(_Inout_ PBW_STATE State, _In_ ULONG ElapsedTicks)
{
    ULONG i;
    ULONG alive = 0;

    State->CurrentTick += ElapsedTicks;

    for (i = 0; i < State->EntryCount; i++) {
        PBW_ENTRY entry = &State->Entries[i];
        ULONG limit = entry->IsDomain ? State->DomainDeletionTicks : State->ServerDeletionTicks;

        if (State->CurrentTick - entry->LastSeenTick > limit) {
            State->Evictions++;
            continue;                   /* let it expire */
        }
        State->Entries[alive++] = *entry;
    }
    State->EntryCount = alive;

    (VOID)g_ValueServerDeletion;
    (VOID)g_ValueDomainDeletion;
}

/* ------------------------------------------------------------------ */
/* Election                                                          */
/* ------------------------------------------------------------------ */

/*
 * When no master answers within the timeout the candidates elect one, ranked by role - a domain master outranks a master,
 * which outranks a backup. Only a master maintains the list, so losing the election changes what this machine does, not merely
 * what it knows.
 * GAP: the election datagrams and the ranking beyond role.
 */
static NTSTATUS
BwHoldElection(_Inout_ PBW_STATE State, _In_ BOOLEAN MasterAnswered, _Out_ PBOOLEAN BecameMaster)
{
    *BecameMaster = FALSE;

    if (MasterAnswered) {
        return STATUS_SUCCESS;          /* nothing to decide */
    }
    if (State->MinConfiguredBrowsers == 0) {
        return STATUS_UNSUCCESSFUL;     /* no browsers configured to elect from */
    }

    State->ElectionsHeld++;
    State->IsMaster = TRUE;
    *BecameMaster = TRUE;
    (VOID)g_ValueFindMasterTimeout;
    (VOID)State->FindMasterTimeout;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* PnP                                                               */
/* ------------------------------------------------------------------ */

/*
 * Network changes arrive as PnP events, which is how the browse list learns that an adapter came or went rather than waiting
 * for a datagram.
 */
static VOID
BwOnPnPEvent(_Inout_ PBW_STATE State, _In_ BOOLEAN Arrival)
{
    if (Arrival) {
        /* A new adapter: restart discovery. */
        State->FindMasterTimeout = 3000;
    }
    (VOID)g_ValueEnablePnp;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BwPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR name[16];
    BOOLEAN becameMaster = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bw, sizeof(g_Bw));
    KeInitializeSpinLock(&g_Bw.Lock);
    ExInitializeRundownProtection(&g_Bw.Rundown);
    g_Bw.FindMasterTimeout = 3000;
    g_Bw.MinConfiguredBrowsers = BW_MIN_BROWSERS;
    g_Bw.ServerDeletionTicks = 3600;
    g_Bw.DomainDeletionTicks = 7200;
    g_Bw.MaxEntries = BW_MAX_ENTRIES;
    g_Bw.MailslotThreshold = 512;
    g_Bw.RefuseReset = TRUE;            /* the attack is real, so the default is to refuse */
    g_Bw.CurrentTick = 1000;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NAMED_PIPE,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bw.Self = deviceObject;

    /* A machine announces itself, then a hostile Reset arrives and is refused, then the list ages out. */
    RtlZeroMemory(name, sizeof(name));
    name[0] = L'W'; name[1] = L'S'; name[2] = L'0'; name[3] = L'1';
    (VOID)BwOnDatagram(&g_Bw, name, 0xC0A80105, FALSE, 64);
    (VOID)BwOnDatagram(&g_Bw, name, 0, TRUE, 0);      /* Reset: refused */
    BwTick(&g_Bw, 4000);                              /* the entry expires */
    (VOID)BwHoldElection(&g_Bw, FALSE, &becameMaster);
    BwOnPnPEvent(&g_Bw, TRUE);

    /* The NetBIOS binding and the datagram interface are GAPs: the NetBIOS headers are not in this header set, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BwPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BwPassThrough;
    return STATUS_SUCCESS;
}
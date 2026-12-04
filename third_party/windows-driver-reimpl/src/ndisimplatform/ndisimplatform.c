/*
 * ndisimplatform.c — Clean-room C reimplementation of Microsoft's NdisImPlatform.sys
 *                     ("Microsoft Network Adapter Multiplexor", 164 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Network Adapter Multiplexor"; three DLLs - ntoskrnl, NDIS and NETIO. Strings include
 *    CreateTeam, IfNetLuid, IfGuid and the control device name, plus an SDDL whose third principal is NS.
 * 2. "Multiplexor" is literal: this is NIC teaming, the LBFO implementation behind Server Manager's "NIC Teaming" feature,
 *    turning several physical adapters into one logical adapter. CreateTeam is the operation that names it.
 * 3. It is the opposite of l2bridge (round 247), and the two are often confused. Bridging CONNECTS two networks by moving
 *    frames between adapters; teaming STRENGTHENS one network by making several adapters behave as one on the same segment.
 * 4. The SDDL brings NS - Network Service - for the first time here, after LS, RC, UD, AC and IU. Network Service gets full
 *    control because teaming is a network management operation performed by network services, while Everyone gets read only,
 *    so anyone may see the team's state and only administrators or the service may change it. The \DosDevices\Global\ prefix
 *    marks the device as cross-session, because a team is machine configuration and not per-user.
 * 5. IfNetLuid and IfGuid are the two identifiers every interface has: a LUID that is unique only for this boot, and a GUID
 *    that persists across reboots. A team has to track both, because a member's LUID changes on restart while its GUID does
 *    not - the same durable-versus-runtime identity problem as TsUsbFlt's interface guids.
 * 6. The fundamental limit worth writing down is that a single TCP connection can only use one adapter, because it needs one
 *    fixed source address. So teaming's "load balancing" is per-FLOW distribution: many connections spread across members,
 *    but one connection never exceeds one link. Teaming does not add bandwidth to a connection, and a failover breaks existing
 *    connections. That is the common misreading of the phrase.
 *    Multipath now appears twice in this project - UFS and SAS multipath for storage, and this for networking - and the
 *    difference is instructive: storage can spread by BLOCK because the file system keeps order, while a network can only
 *    spread by FLOW because TCP owns ordering and knows nothing about the adapters beneath it.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full set of teaming modes.
 *  - The distribution hash.
 *  - Failure detection.
 *  - The NDIS intermediate-driver interface.
 *  - How configuration is persisted.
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

#define NP_POOL_TAG 0x6d69706eu   /* 'npim' */
#define NP_MAX_TEAMS 2
#define NP_MAX_MEMBERS 4

/* The teaming modes Windows offers. */
typedef enum _NP_MODE {
    NpModeSwitchIndependent = 0,    /* the switch sees nothing: failover only */
    NpModeStatic,                   /* requires a switch-configured LAG */
    NpModeLacp                      /* 802.3ad link aggregation */
} NP_MODE;

typedef struct _NP_MEMBER {
    ULONG       IfNetLuid;          /* unique for this boot only */
    GUID        IfGuid;             /* persists across reboots */
    ULONG64     BytesSent;
    ULONG       FlowsAssigned;
    BOOLEAN     Up;
} NP_MEMBER, *PNP_MEMBER;

typedef struct _NP_TEAM {
    ULONG       TeamId;
    WCHAR       Name[32];
    NP_MODE     Mode;
    NP_MEMBER   Members[NP_MAX_MEMBERS];
    ULONG       MemberCount;
    ULONG       ActiveMember;
    ULONG       Failovers;
    BOOLEAN     Created;
} NP_TEAM, *PNP_TEAM;

typedef struct _NP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NP_TEAM         Teams[NP_MAX_TEAMS];
    ULONG           TeamCount;
    ULONG           FlowsSpread;
    ULONG           ConfigChanges;
    ULONG           RevertedChanges;    /* "reverting find": a change that had to be rolled back */
    BOOLEAN         ControlDeviceReady;
    EX_RUNDOWN_REF  Rundown;
} NP_STATE, *PNP_STATE;

static NP_STATE g_Np;

/* ------------------------------------------------------------------ */
/* Teams                                                             */
/* ------------------------------------------------------------------ */

/*
 * CreateTeam is the operation the whole driver exists for. Every member carries BOTH identifiers: the LUID is what NDIS uses at
 * runtime and changes on reboot, the GUID is what survives, so the team must be persisted by GUID and looked up by LUID.
 * GAP: the NDIS intermediate-driver binding and the persistence.
 */
static NTSTATUS
NpCreateTeam(_Inout_ PNP_STATE State, _In_ PCWSTR Name, _In_ NP_MODE Mode, _Out_ PULONG TeamId)
{
    KIRQL irql;
    PNP_TEAM team;
    ULONG i;

    if (Name == NULL || Mode > NpModeLacp) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TeamCount >= NP_MAX_TEAMS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    team = &State->Teams[State->TeamCount++];
    RtlZeroMemory(team, sizeof(*team));
    team->TeamId = State->TeamCount;
    for (i = 0; i < 31 && Name[i] != L'\0'; i++) {
        team->Name[i] = Name[i];
    }
    team->Mode = Mode;
    team->Created = TRUE;
    State->ConfigChanges++;
    KeReleaseSpinLock(&State->Lock, irql);

    *TeamId = team->TeamId;
    return STATUS_SUCCESS;
}

static NTSTATUS
NpAddMember(_Inout_ PNP_STATE State, _In_ ULONG TeamId, _In_ ULONG IfNetLuid, _In_ const GUID *IfGuid)
{
    ULONG i;

    if (IfGuid == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->TeamCount; i++) {
        PNP_TEAM team = &State->Teams[i];

        if (team->TeamId != TeamId) {
            continue;
        }
        if (team->MemberCount >= NP_MAX_MEMBERS) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        team->Members[team->MemberCount].IfNetLuid = IfNetLuid;
        team->Members[team->MemberCount].IfGuid = *IfGuid;
        team->Members[team->MemberCount].Up = TRUE;
        team->MemberCount++;
        State->ConfigChanges++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Distribution                                                      */
/* ------------------------------------------------------------------ */

/*
 * Load balancing here is PER FLOW, and that is the limit worth naming: a single TCP connection needs one fixed source address, so
 * it can never span two adapters. Many flows spread across members; one flow never exceeds one link. Teaming does not add
 * bandwidth to a connection.
 * GAP: the real hash, which keys on addresses and ports to keep a flow sticky to a member.
 */
static NTSTATUS
NpAssignFlow(_Inout_ PNP_STATE State, _In_ ULONG TeamId, _In_ ULONG FlowHash,
             _Out_ PULONG MemberIndex)
{
    ULONG i;
    ULONG up = 0;
    ULONG chosen;

    for (i = 0; i < State->TeamCount; i++) {
        PNP_TEAM team = &State->Teams[i];

        if (team->TeamId != TeamId) {
            continue;
        }
        /* Count live members first, because a selection among dead ones is worthless. */
        for (ULONG m = 0; m < team->MemberCount; m++) {
            if (team->Members[m].Up) {
                up++;
            }
        }
        if (up == 0) {
            return STATUS_UNSUCCESSFUL;     /* the whole team is down */
        }

        chosen = FlowHash % team->MemberCount;
        if (!team->Members[chosen].Up) {
            /* Fall back to the active member rather than failing a flow. */
            chosen = team->ActiveMember;
        }
        team->Members[chosen].FlowsAssigned++;
        State->FlowsSpread++;
        *MemberIndex = chosen;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Failover                                                          */
/* ------------------------------------------------------------------ */

/*
 * A member going down moves traffic to a survivor. Existing connections break - a failover is not invisible, and pretending
 * otherwise would be the kind of lie this project keeps noting.
 */
static NTSTATUS
NpOnMemberDown(_Inout_ PNP_STATE State, _In_ ULONG TeamId, _In_ ULONG IfNetLuid)
{
    ULONG i;

    for (i = 0; i < State->TeamCount; i++) {
        PNP_TEAM team = &State->Teams[i];
        ULONG m;

        if (team->TeamId != TeamId) {
            continue;
        }
        for (m = 0; m < team->MemberCount; m++) {
            if (team->Members[m].IfNetLuid != IfNetLuid) {
                continue;
            }
            team->Members[m].Up = FALSE;

            /* Pick any survivor as the new active member. */
            for (ULONG k = 0; k < team->MemberCount; k++) {
                if (team->Members[k].Up) {
                    team->ActiveMember = k;
                    break;
                }
            }
            team->Failovers++;
            return STATUS_SUCCESS;
        }
        return STATUS_INVALID_PARAMETER;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

/*
 * "reverting find" in the diagnostic string says a configuration change can fail part-way and be rolled back, which is what a
 * machine-level setting written by a service has to do: either the new team is consistent or the old one stays.
 */
static NTSTATUS
NpProcessConfigChange(_Inout_ PNP_STATE State, _In_ BOOLEAN ChangeValid)
{
    State->ConfigChanges++;

    if (!ChangeValid) {
        State->RevertedChanges++;
        return STATUS_UNSUCCESSFUL;         /* rolled back: the previous configuration stands */
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    GUID guid1;
    GUID guid2;
    ULONG teamId = 0;
    ULONG memberIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Np, sizeof(g_Np));
    KeInitializeSpinLock(&g_Np.Lock);
    ExInitializeRundownProtection(&g_Np.Rundown);
    g_Np.ControlDeviceReady = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Np.Self = deviceObject;

    /* A switch-independent team of two adapters: a flow is assigned, a member dies, another takes over. */
    (VOID)NpCreateTeam(&g_Np, L"Team0", NpModeSwitchIndependent, &teamId);

    RtlZeroMemory(&guid1, sizeof(guid1));
    guid1.Data1 = 0x11111111;
    RtlZeroMemory(&guid2, sizeof(guid2));
    guid2.Data1 = 0x22222222;

    (VOID)NpAddMember(&g_Np, teamId, 100, &guid1);
    (VOID)NpAddMember(&g_Np, teamId, 101, &guid2);
    (VOID)NpAssignFlow(&g_Np, teamId, 0x1234, &memberIndex);
    (VOID)NpOnMemberDown(&g_Np, teamId, 101);
    (VOID)NpProcessConfigChange(&g_Np, FALSE);   /* rolled back */

    /* The NDIS IM registration, the control device and the teaming hash are GAPs: ndis.h and the teaming headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NpPassThrough;
    return STATUS_SUCCESS;
}
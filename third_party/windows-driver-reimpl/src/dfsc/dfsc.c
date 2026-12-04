/*
 * dfsc.c — Clean-room C reimplementation of Microsoft's dfsc.sys
 *            ("DFS Namespace Client Driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "DFS Namespace Client Driver"; service group
 *    Network. .text is only 25267 bytes but the PAGE section is 103975 - most of
 *    the code is paginated, which makes sense: it waits on network round trips.
 *    Four DLLs, 166 imports: ntoskrnl (146), MUP (7), ksecdd (5), msrpc (8).
 * 2. Each of the three non-ntoskrnl DLLs tells you one thing:
 *      MUP's seven MupSurrogate* calls - this driver IS a MUP provider. It
 *          registers itself (RegisterProviderEx), resolves prefixes, and checks
 *          or purges the NEGATIVE cache, which is the memory of "nobody claimed
 *          this path" that stops repeated failed attempts.
 *      ksecdd's five Sspi* calls - it builds an AUTH IDENTITY to reach the
 *          referral server; a DFS query is an SMB operation and needs credentials.
 *      msrpc's eight calls including Ndr64AsyncClientCall - the referral is
 *          fetched by RPC from the domain controller's Netlogon service.
 * 3. The rest of the mechanism:
 *      IoCreateFileEx plus the ECP set - once a referral is resolved the create
 *          is re-issued with an extra create parameter, the same technique MUP
 *          and bindflt use.
 *      the AVL table set - the referral cache, keyed by namespace prefix, with
 *          FullAvl variants for duplicates.
 *      the silo family (ten calls) - one DFS client per container.
 *      SeCreateClientSecurityFromSubjectContext + SeImpersonateClientEx - the
 *          referral is fetched AS THE CALLER, not as SYSTEM.
 *      a coalescable timer plus ScavengerThreadIntervalSeconds and
 *          MaxEntriesDeletedPerInterval - there is a scavenger that deletes
 *          expired entries in bounded batches.
 * 4. Strings show TWO TTL families (referral and domain) each with a multiplier,
 *    two cache ceilings in KB, UseDcLocatorSiteName with SiteName (pick the
 *    nearest DC by AD site), and two referral kinds: ROOT_REF and LINK_REF.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The referral message structure and its fields.
 *  - The cache key normalisation rules.
 *  - Where the site name comes from.
 *  - The scavenger scheduling and budget.
 *  - The Netlogon RPC interface.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_OBJECT_PATH_NOT_FOUND
#define STATUS_OBJECT_PATH_NOT_FOUND ((NTSTATUS)0xC000003AL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI NTSTATUS NTAPI SeCreateClientSecurityFromSubjectContext(_In_ PVOID SubjectContext,
                                                                   _In_opt_ PVOID ClientSecurityQos,
                                                                   _In_ BOOLEAN ServerIsRemote,
                                                                   _Out_ PVOID ClientContext);
NTKERNELAPI VOID NTAPI SeDeleteClientSecurity(_In_ PVOID ClientContext);
NTKERNELAPI VOID NTAPI SeImpersonateClientEx(_In_ PVOID ClientContext, _In_opt_ PVOID ServerThread);
NTKERNELAPI NTSTATUS NTAPI PsRegisterSiloMonitor(_In_ PVOID Monitor, _Out_ PVOID *SiloMonitor);

#define DF_POOL_TAG 0x63736664u   /* 'dfsc' */
#define DF_MAX_CACHE 64

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\DfsClient";
static const WCHAR g_NetlogonParams[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Netlogon\\Parameters";
static const WCHAR g_ValueDisableDfs[] = L"DisableDfs";
static const WCHAR g_ValueLoopback[] = L"EnableDfsLoopbackTargets";
static const WCHAR g_ValueLinkedConnections[] = L"EnableLinkedConnections";
static const WCHAR g_ValueReferralTtl[] = L"MaxReferralTTLInSeconds";
static const WCHAR g_ValueReferralMultiplier[] = L"ReferralTTLMultiplier";
static const WCHAR g_ValueDomainTtl[] = L"MaxDomainTTLInSeconds";
static const WCHAR g_ValueReferralCacheKb[] = L"MaxReferralCacheKBytes";
static const WCHAR g_ValueScavengerInterval[] = L"ScavengerThreadIntervalSeconds";
static const WCHAR g_ValueMaxDeleted[] = L"MaxEntriesDeletedPerInterval";
static const WCHAR g_ValueUseSiteName[] = L"UseDcLocatorSiteName";
static const WCHAR g_ValueSiteName[] = L"SiteName";

/* Two referral kinds, from the ROOT_REF / LINK_REF strings. */
typedef enum _DF_REF_KIND {
    DfRefRoot = 0,          /* ROOT_REF */
    DfRefLink               /* LINK_REF */
} DF_REF_KIND;

typedef struct _DF_REFERRAL {
    UNICODE_STRING  Key;                /* namespace prefix */
    UNICODE_STRING  Target;             /* where it points */
    DF_REF_KIND     Kind;
    ULONG64         ExpiresAt;          /* TTL, in tick units */
    ULONG           TtlSeconds;
    BOOLEAN         Negative;           /* negative cache entry */
    LIST_ENTRY      Link;               /* the AVL index in the original */
} DF_REFERRAL, *PDF_REFERRAL;

typedef struct _DF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LIST_ENTRY      Referrals;
    ULONG           EntryCount;
    ULONG64         CurrentTime;
    ULONG           ReferralTtl;
    ULONG           ReferralMultiplier;
    ULONG           DomainTtl;
    ULONG           ReferralCacheCeilingKb;
    ULONG           ScavengerIntervalSeconds;
    ULONG           MaxDeletedPerInterval;
    KTIMER          ScavengerTimer;
    KDPC            ScavengerDpc;
    UNICODE_STRING  SiteName;
    BOOLEAN         DfsDisabled;
    BOOLEAN         AllowLoopback;
    BOOLEAN         UseDcLocatorSite;
    EX_RUNDOWN_REF  Rundown;
} DF_STATE, *PDF_STATE;

static DF_STATE g_Df;

/* ------------------------------------------------------------------ */
/* Referral cache                                                    */
/* ------------------------------------------------------------------ */

/*
 * Lookup is by namespace prefix; a miss means an RPC to the domain controller.
 * The negative cache records "nothing claimed this", so a bad path does not cost
 * a network round trip every time.
 * GAP: the cache key normalisation rules.
 */
static PDF_REFERRAL
DfLookupReferral(_Inout_ PDF_STATE State, _In_ PCUNICODE_STRING Prefix,
                 _Out_ PBOOLEAN NegativeHit)
{
    PLIST_ENTRY entry;

    *NegativeHit = FALSE;
    for (entry = State->Referrals.Flink; entry != &State->Referrals; entry = entry->Flink) {
        PDF_REFERRAL referral = CONTAINING_RECORD(entry, DF_REFERRAL, Link);

        if (referral->ExpiresAt != 0 && referral->ExpiresAt < State->CurrentTime) {
            continue;               /* expired */
        }
        if (RtlPrefixUnicodeString(&referral->Key, Prefix, TRUE)) {
            *NegativeHit = referral->Negative;
            return referral;
        }
    }
    return NULL;
}

static NTSTATUS
DfInsertReferral(_Inout_ PDF_STATE State, _In_ PCUNICODE_STRING Prefix,
                 _In_ PCUNICODE_STRING Target, _In_ DF_REF_KIND Kind, _In_ BOOLEAN Negative)
{
    PDF_REFERRAL referral;
    KIRQL irql;
    ULONG ttl;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EntryCount >= DF_MAX_CACHE) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    referral = (PDF_REFERRAL)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*referral),
                                             DF_POOL_TAG);
    if (referral == NULL) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(referral, sizeof(*referral));

    /* Domain referrals live longer than plain ones; each has its own ceiling. */
    ttl = (Kind == DfRefRoot) ? State->DomainTtl : State->ReferralTtl;
    ttl *= (State->ReferralMultiplier == 0) ? 1 : State->ReferralMultiplier;

    referral->Key = *Prefix;
    referral->Target = *Target;
    referral->Kind = Kind;
    referral->TtlSeconds = ttl;
    referral->ExpiresAt = State->CurrentTime + ttl;
    referral->Negative = Negative;

    InsertTailList(&State->Referrals, &referral->Link);
    State->EntryCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Scavenger                                                         */
/* ------------------------------------------------------------------ */

/*
 * Entries expire, and a scavenger deletes them in bounded batches so a large
 * cache does not stall the system in one pass.
 * GAP: the scheduling and the batch budget.
 */
static ULONG
DfScavenge(_Inout_ PDF_STATE State)
{
    PLIST_ENTRY entry;
    PLIST_ENTRY next;
    ULONG deleted = 0;
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    for (entry = State->Referrals.Flink; entry != &State->Referrals && deleted < State->MaxDeletedPerInterval; entry = next) {
        PDF_REFERRAL referral = CONTAINING_RECORD(entry, DF_REFERRAL, Link);

        next = entry->Flink;
        if (referral->ExpiresAt != 0 && referral->ExpiresAt < State->CurrentTime) {
            RemoveEntryList(&referral->Link);
            State->EntryCount--;
            deleted++;
        }
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueScavengerInterval;
    (VOID)g_ValueMaxDeleted;
    return deleted;
}

static VOID
DfScavengerDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    PDF_STATE state = (PDF_STATE)Context;
    LARGE_INTEGER due;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (state == NULL) {
        return;
    }
    state->CurrentTime++;
    (VOID)DfScavenge(state);

    due.QuadPart = -((LONGLONG)state->ScavengerIntervalSeconds * 10000000);
    KeSetCoalescableTimer(&state->ScavengerTimer, due, 0, 50, &state->ScavengerDpc);
}

/* ------------------------------------------------------------------ */
/* Referral fetch                                                    */
/* ------------------------------------------------------------------ */

/*
 * The RPC goes out AS THE CALLER: the subject context is captured, a client
 * security context is built from it, and the thread impersonates before the call.
 * GAP: the Netlogon RPC interface and the referral message layout.
 */
static NTSTATUS
DfFetchReferral(_Inout_ PDF_STATE State, _In_ PVOID SubjectContext,
                _In_ PCUNICODE_STRING Prefix, _Out_ PUNICODE_STRING Target)
{
    PVOID clientContext = NULL;
    NTSTATUS status;

    status = SeCreateClientSecurityFromSubjectContext(SubjectContext, NULL, TRUE, &clientContext);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    SeImpersonateClientEx(clientContext, NULL);
    /* GAP: Ndr64AsyncClientCall to the Netlogon DFS referral service. */
    SeDeleteClientSecurity(clientContext);

    (VOID)State;
    (VOID)Prefix;
    *Target = *Prefix;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Provider registration (the MUP surrogate interface)               */
/* ------------------------------------------------------------------ */

/*
 * dfsc is one of MUP's providers. The seven MupSurrogate* imports are the
 * interface: register, resolve a prefix, get the provider device object, and
 * consult or purge the negative cache.
 * GAP: the interface signatures, which are not in this header set.
 */
typedef struct _DF_PROVIDER {
    UNICODE_STRING  Prefix;             /* what this provider claims */
    PVOID           DeviceObject;
    BOOLEAN         Registered;
} DF_PROVIDER, *PDF_PROVIDER;

static NTSTATUS
DfRegisterWithMup(_Inout_ PDF_STATE State)
{
    UNREFERENCED_PARAMETER(State);
    /* GAP: MupSurrogateRegisterProviderEx, MupSurrogateResolvePrefix,
     * MupSurrogateCheckNegativeCache, MupSurrogatePurgeNegativeCacheEntry,
     * MupSurrogateGetUncProviderDeviceObject,
     * MupSurrogateRestoreFileNameInFileObject, MupSurrogateDeregisterProvider. */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
DfCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PDF_STATE state = (PDF_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    PDF_REFERRAL referral;
    BOOLEAN negative = FALSE;
    NTSTATUS status;

    if (state->DfsDisabled) {
        Irp->IoStatus.Status = STATUS_OBJECT_PATH_NOT_FOUND;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_OBJECT_PATH_NOT_FOUND;
    }

    if (stack->FileObject == NULL) {
        Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_UNSUCCESSFUL;
    }

    referral = DfLookupReferral(state, &stack->FileObject->FileName, &negative);
    if (referral != NULL && negative) {
        status = STATUS_OBJECT_PATH_NOT_FOUND;
    } else if (referral != NULL) {
        /* GAP: IoCreateFileEx against referral->Target with an ECP attached. */
        status = STATUS_SUCCESS;
    } else {
        status = STATUS_SUCCESS;    /* fetched lazily; GAP */
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
DfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Df, sizeof(g_Df));
    KeInitializeSpinLock(&g_Df.Lock);
    InitializeListHead(&g_Df.Referrals);
    ExInitializeRundownProtection(&g_Df.Rundown);
    KeInitializeTimer(&g_Df.ScavengerTimer);
    KeInitializeDpc(&g_Df.ScavengerDpc, DfScavengerDpc, &g_Df);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    /* Defaults; the DFS and Netlogon parameter keys override them. */
    g_Df.ReferralTtl = 1800;
    g_Df.ReferralMultiplier = 1;
    g_Df.DomainTtl = 3600;
    g_Df.ReferralCacheCeilingKb = 4096;
    g_Df.ScavengerIntervalSeconds = 300;
    g_Df.MaxDeletedPerInterval = 64;
    g_Df.UseDcLocatorSite = TRUE;
    RtlInitUnicodeString(&g_Df.SiteName, L"");

    status = IoCreateDevice(DriverObject, sizeof(DF_STATE), &name,
                            FILE_DEVICE_NETWORK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Df.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Df;

    (VOID)DfRegisterWithMup(&g_Df);

    (VOID)&DfFetchReferral;
    (VOID)&DfInsertReferral;
    (VOID)g_NetlogonParams;
    (VOID)g_ValueDisableDfs;
    (VOID)g_ValueLoopback;
    (VOID)g_ValueLinkedConnections;
    (VOID)g_ValueReferralTtl;
    (VOID)g_ValueReferralMultiplier;
    (VOID)g_ValueDomainTtl;
    (VOID)g_ValueReferralCacheKb;
    (VOID)g_ValueUseSiteName;
    (VOID)g_ValueSiteName;
    (VOID)PsRegisterSiloMonitor;
    (VOID)RtlInitializeGenericTableAvl;
    (VOID)IoCreateFileEx;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = DfCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DfPassThrough;
    return STATUS_SUCCESS;
}
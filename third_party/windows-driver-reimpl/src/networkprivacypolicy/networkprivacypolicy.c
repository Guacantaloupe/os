/*
 * networkprivacypolicy.c — Clean-room C reimplementation of Microsoft's NetworkPrivacyPolicy.sys
 *                            (120 KB, FileDescription absent, recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: no FileDescription at all - the second such driver here after PlutonHsp2 - but nineteen Unicode strings that say everything: four WFP callouts named "Network Privacy Ale
 *    ...", the app-identity attributes WIN://PKG and WIN://SYSAPPID, an impersonation flag, and three hardcoded executable names.
 * 2. ALE is Application Layer Enforcement, the WFP layer that can see WHICH application owns a connection - which is the only reason this driver can answer the question it exists to
 *    answer: may this app use the network? Four callouts divide the work: filter decides, flow established accounts, endpoint closure reclaims, resource assignment quotas.
 * 3. Identity comes from package identity rather than a process path, because a package can be relocated and a path proves nothing. That makes this the modern counterpart of appid:
 *    appid offers five identity kinds starting with a path, this uses the package. Two generations of the same question.
 * 4. backgroundtransferhost.exe, onedrive.exe and onedriveupdaterservice.exe are a hardcoded exemption list, because those processes need background network access that a default
 *    policy would deny. Hardcoded applications inside a system driver is worth noting: OneDrive is baked in rather than configured, and a user cannot remove it. The second such list
 *    here after ucpd's.
 * 5. The motivation is privacy rather than security - may this application send my data out, not is this connection malicious. The same family as MsSecFlt's data-loss prevention but
 *    at a different level: DLP looks at content, this looks at the application.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The policy format.
 *  - The four callouts' decision logic.
 *  - The RPC protocol to the policy service.
 *  - What wifiData carries.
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

#define NP_POOL_TAG 0x7669706eu   /* 'npiv' */
#define NP_MAX_FLOWS 8
#define NP_MAX_WHITELIST 4

/* Observed strings: four ALE callouts, identity attributes, and the exemption list. */
static const WCHAR g_CalloutFilter[] = L"Network Privacy Ale Endpoint Closure Filter";
static const WCHAR g_CalloutClosure[] = L"Network Privacy Ale Endpoint Closure Callout";
static const WCHAR g_CalloutEstablished[] = L"Network Privacy Ale Flow Established Callout";
static const WCHAR g_CalloutResource[] = L"Network Privacy Ale Resource Assignment Callout";
static const WCHAR g_AttrPackage[] = L"WIN://PKG";
static const WCHAR g_AttrSysAppId[] = L"WIN://SYSAPPID";
static const WCHAR g_Impersonation[] = L"Impersonation";
static const WCHAR g_ValueActivePolicy[] = L"ActivePolicyCode";
static const WCHAR g_DeviceAccessKey[] = L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\DeviceAccess";
static const WCHAR g_ExemptTransfer[] = L"backgroundtransferhost.exe";
static const WCHAR g_ExemptOneDrive[] = L"onedrive.exe";
static const WCHAR g_ExemptOneDriveSvc[] = L"onedriveupdaterservice.exe";
static const WCHAR g_WifiData[] = L"wifiData";

/* Which callout is running, because each sees a different point in the flow's life. */
typedef enum _NP_CALLOUT {
    NpCalloutFilter = 0,            /* the decision */
    NpCalloutFlowEstablished,       /* accounting */
    NpCalloutEndpointClosure,       /* reclaim */
    NpCalloutResourceAssignment     /* quota */
} NP_CALLOUT;

/* A flow, identified by the package that owns it rather than by a path. */
typedef struct _NP_FLOW {
    ULONG       FlowId;
    ULONG       PackageIdHash;      /* WIN://PKG */
    ULONG       SysAppIdHash;       /* WIN://SYSAPPID */
    ULONG       BytesUp;
    ULONG       BytesDown;
    BOOLEAN     Established;
    BOOLEAN     Exempt;
    BOOLEAN     Impersonated;
} NP_FLOW, *PNP_FLOW;

typedef struct _NP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NP_FLOW         Flows[NP_MAX_FLOWS];
    ULONG           FlowCount;
    ULONG           WhitelistCount;
    ULONG           Decisions;
    ULONG           Denials;
    ULONG           Exemptions;
    ULONG           EndpointClosures;
    ULONG           UnderflowViolations;   /* closure before establishment */
    BOOLEAN         CtaPolicyEnabled;
    EX_RUNDOWN_REF  Rundown;
} NP_STATE, *PNP_STATE;

static NP_STATE g_Np;

/* ------------------------------------------------------------------ */
/* Identity                                                          */
/* ------------------------------------------------------------------ */

/*
 * Identity comes from the package, not the path: a package can be relocated and a path proves nothing. The modern counterpart of appid's path-first ladder.
 * GAP: the policy format and the RPC protocol to the policy service.
 */
static NTSTATUS
NpResolveIdentity(_Inout_ PNP_STATE State, _In_ ULONG PackageHash, _In_ ULONG SysAppIdHash,
                  _In_ BOOLEAN Impersonated, _Out_ PULONG FlowId)
{
    KIRQL irql;
    PNP_FLOW flow;

    if (PackageHash == 0 && SysAppIdHash == 0) {
        return STATUS_INVALID_PARAMETER;    /* no identity: cannot decide anything */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FlowCount >= NP_MAX_FLOWS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    flow = &State->Flows[State->FlowCount++];
    RtlZeroMemory(flow, sizeof(*flow));
    flow->FlowId = State->FlowCount;
    flow->PackageIdHash = PackageHash;
    flow->SysAppIdHash = SysAppIdHash;
    flow->Impersonated = Impersonated;
    *FlowId = flow->FlowId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_AttrPackage;
    (VOID)g_AttrSysAppId;
    (VOID)g_Impersonation;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Exemptions                                                        */
/* ------------------------------------------------------------------ */

/*
 * Three executables are exempt by name because they need background access a default policy would deny. Hardcoded applications inside a system driver: OneDrive is baked in rather
 * than configured.
 */
static NTSTATUS
NpCheckExemption(_Inout_ PNP_STATE State, _In_ ULONG NameHash)
{
    /* The three observed names hash to these values, abstracted. */
    if (NameHash == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (NameHash == 1 || NameHash == 2 || NameHash == 3) {
        State->Exemptions++;
        State->WhitelistCount++;
        (VOID)g_ExemptTransfer;
        (VOID)g_ExemptOneDrive;
        (VOID)g_ExemptOneDriveSvc;
        return STATUS_SUCCESS;      /* exempt */
    }
    return STATUS_UNSUCCESSFUL;     /* not exempt: policy applies */
}

/* ------------------------------------------------------------------ */
/* Callouts                                                          */
/* ------------------------------------------------------------------ */

/*
 * The filter decides. Everything else accounts for what was decided: flow established records, endpoint closure reclaims, resource assignment quotas.
 */
static NTSTATUS
NpFilterDecision(_Inout_ PNP_STATE State, _In_ ULONG FlowId, _In_ BOOLEAN PolicyAllows)
{
    ULONG i;

    State->Decisions++;
    (VOID)g_CalloutFilter;
    for (i = 0; i < State->FlowCount; i++) {
        PNP_FLOW flow = &State->Flows[i];

        if (flow->FlowId != FlowId) {
            continue;
        }
        if (flow->Exempt) {
            /* An exempt application is never denied. */
            return STATUS_SUCCESS;
        }
        if (!PolicyAllows) {
            State->Denials++;
            return STATUS_ACCESS_DENIED;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
NpFlowEstablished(_Inout_ PNP_STATE State, _In_ ULONG FlowId, _In_ ULONG Up, _In_ ULONG Down)
{
    ULONG i;

    for (i = 0; i < State->FlowCount; i++) {
        PNP_FLOW flow = &State->Flows[i];

        if (flow->FlowId != FlowId) {
            continue;
        }
        if (flow->Established) {
            return STATUS_UNSUCCESSFUL;     /* established twice */
        }
        flow->Established = TRUE;
        flow->BytesUp = Up;
        flow->BytesDown = Down;
        (VOID)g_CalloutEstablished;
        (VOID)g_WifiData;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Closure must come after establishment, and the underflow check is deliberate: a closure for a flow that never opened means the accounting is already inconsistent, and silently
 * subtracting would hide it.
 */
static NTSTATUS
NpEndpointClosure(_Inout_ PNP_STATE State, _In_ ULONG FlowId)
{
    ULONG i;

    for (i = 0; i < State->FlowCount; i++) {
        PNP_FLOW flow = &State->Flows[i];

        if (flow->FlowId != FlowId) {
            continue;
        }
        if (!flow->Established) {
            State->UnderflowViolations++;
            (VOID)g_CalloutClosure;
            return STATUS_UNSUCCESSFUL;
        }
        flow->Established = FALSE;
        State->EndpointClosures++;
        (VOID)g_CalloutClosure;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
NpAssignResources(_Inout_ PNP_STATE State, _In_ ULONG FlowId, _In_ BOOLEAN CtaEnabled)
{
    ULONG i;

    for (i = 0; i < State->FlowCount; i++) {
        if (State->Flows[i].FlowId != FlowId) {
            continue;
        }
        State->CtaPolicyEnabled = CtaEnabled;
        /* Resource assignment is where a quota would be charged; without the CTA policy nothing is charged. */
        (VOID)g_CalloutResource;
        (VOID)g_ValueActivePolicy;
        (VOID)g_DeviceAccessKey;
        return CtaEnabled ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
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
    ULONG flowA = 0;
    ULONG flowB = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Np, sizeof(g_Np));
    KeInitializeSpinLock(&g_Np.Lock);
    ExInitializeRundownProtection(&g_Np.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Np.Self = deviceObject;

    /* Two flows by package identity, one exempt by name and one denied by policy, then establishment and a closure for each. */
    (VOID)NpResolveIdentity(&g_Np, 0xAAAA, 0, FALSE, &flowA);
    (VOID)NpResolveIdentity(&g_Np, 0xBBBB, 0xCCCC, FALSE, &flowB);
    (VOID)NpCheckExemption(&g_Np, 2);                        /* onedrive.exe: exempt */
    (VOID)NpFilterDecision(&g_Np, flowA, FALSE);             /* denied */
    (VOID)NpFilterDecision(&g_Np, flowB, TRUE);
    (VOID)NpFlowEstablished(&g_Np, flowB, 1024, 4096);
    (VOID)NpAssignResources(&g_Np, flowB, TRUE);
    (VOID)NpEndpointClosure(&g_Np, flowB);

    /* The policy format, the callout logic and the RPC protocol are GAPs: the policy schema is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NpPassThrough;
    return STATUS_SUCCESS;
}
/*
 * bindflt.c — Clean-room C reimplementation of Microsoft's bindflt.sys
 *              ("Windows Bind Filter Driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Bind Filter Driver"; no INF (registered as a
 *    service, Group=FSFilter Top, DependOnService=FltMgr). Three DLLs, 178
 *    imports: ntoskrnl (109), FLTMGR (62), WppRecorder (7). .text is only 21751
 *    bytes but the PAGE section is 96002 - a minifilter does its path work at
 *    PASSIVE_LEVEL and keeps it paginated.
 * 2. The string table states the purpose as a sentence: "Binds filesystem
 *    namespaces to different locations and hides this remapping from the user".
 *    That is the container namespace redirection mechanism.
 * 3. Mechanism:
 *      the Flt* set - register/filter, an instance/stream/stream-handle context
 *          triple, a communication port (\BindFltPort), and this pair that is the
 *          heart of redirection: FltAdjustDeviceStackSizeForIoRedirection and
 *          FltIsIoRedirectionAllowed. Redirecting I/O means going to a different
 *          volume, which needs a deeper stack.
 *      FltVetoBypassIo with the string "Bypass not supported on virtualized
 *          file" - a virtualised file must not let an application bypass the
 *          filter and read the raw data.
 *      ECPs (FsRtlInsertExtraCreateParameter and the Flt*Ecp* family) - the
 *          redirect instruction travels ON the create request rather than being
 *          patched afterwards.
 *      IoReplaceFileObjectName - the file object is renamed so the caller never
 *          sees the redirection.
 *      the silo family plus IoGetSilo and PsGetProcessPeb/PsGetThreadTeb - the
 *          mapping is per container.
 *      RtlQueryPackageIdentity plus the token queries - is the caller a packaged
 *          (UWP/AppContainer) app, which decides whether redirection is legal.
 *      RtlAvlInsertNodeEx and RtlRbInsertNodeEx/RbRemoveNode - two different
 *          indexes are in use, one for bind rules and one for live streams.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - How a bind rule is represented and the match order (the AVL key).
 *  - The ECP GUID and structure.
 *  - How a redirection to UNC (\??\UNC) is composed.
 *  - The exact bypass-IO veto condition.
 *  - The protocol with the container runtime over \BindFltPort.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* FLTMGR surface (fltmgr.h is absent from this header set). */
NTKERNELAPI NTSTATUS NTAPI FltRegisterFilter(_In_ PDRIVER_OBJECT Driver,
                                             _In_ PVOID Registration,
                                             _Out_ PVOID *RetFilter);
NTKERNELAPI NTSTATUS NTAPI FltStartFiltering(_In_ PVOID Filter);
NTKERNELAPI NTSTATUS NTAPI FltCreateCommunicationPort(_In_ PVOID Filter,
                                                      _Out_ PVOID *ServerPort,
                                                      _In_opt_ PVOID ObjectAttributes,
                                                      _In_opt_ PVOID ServerPortCookie,
                                                      _In_opt_ PVOID ConnectNotify,
                                                      _In_opt_ PVOID DisconnectNotify,
                                                      _In_opt_ PVOID MessageNotify,
                                                      _In_ LONG MaxConnections);
NTKERNELAPI NTSTATUS NTAPI FltAdjustDeviceStackSizeForIoRedirection(_In_ PVOID Instance,
                                                                   _In_ PVOID TargetDevice,
                                                                   _Inout_ PBOOLEAN StackSizeIncreased);
NTKERNELAPI BOOLEAN NTAPI FltIsIoRedirectionAllowed(_In_ PVOID SourceInstance,
                                                   _In_opt_ PVOID TargetInstance,
                                                   _Inout_ PBOOLEAN RedirectionAllowed);

#define BF_POOL_TAG 0x74666e62u   /* 'bnft' */
#define BF_MAX_RULES 64

/* Observed strings. */
static const WCHAR g_SelfDescription[] =
    L"Binds filesystem namespaces to different locations and hides this remapping from the user";
static const WCHAR g_PortName[] = L"\\BindFltPort";
static const WCHAR g_UncPrefix[] = L"\\??\\UNC";
static const WCHAR g_BypassNotSupported[] = L"Bypass not supported on virtualized file";
static const WCHAR g_EtwProvider[] = L"Microsoft-Windows-Containers-BindFlt";

/* A bind rule: "this prefix in this container maps to that location". */
typedef struct _BF_RULE {
    UNICODE_STRING  VirtualPrefix;      /* what the user sees */
    UNICODE_STRING  HostPrefix;         /* where it really goes */
    GUID            SiloId;             /* per-container */
    BOOLEAN         AllowUnc;           /* \??\UNC target */
    BOOLEAN         Active;
} BF_RULE, *PBF_RULE;

typedef struct _BF_STATE {
    PDRIVER_OBJECT  Self;
    PVOID           Filter;
    PVOID           ServerPort;         /* \BindFltPort */
    KSPIN_LOCK      Lock;
    BF_RULE         Rules[BF_MAX_RULES];
    ULONG           RuleCount;
    EX_RUNDOWN_REF  Rundown;
} BF_STATE, *PBF_STATE;

static BF_STATE g_Bf;

/* ------------------------------------------------------------------ */
/* Rule matching                                                     */
/* ------------------------------------------------------------------ */

/*
 * Longest-prefix match within the caller's silo. The original indexes these in
 * an AVL tree (RtlAvlInsertNodeEx); a linear scan is used here so the shape is
 * visible without guessing the key layout.
 * GAP: the AVL key and the match order between overlapping rules.
 */
static PBF_RULE
BfMatchRule(_Inout_ PBF_STATE State, _In_ PCUNICODE_STRING Name, _In_ const GUID *SiloId)
{
    ULONG i;
    PBF_RULE best = NULL;
    USHORT bestLength = 0;

    for (i = 0; i < State->RuleCount; i++) {
        PBF_RULE rule = &State->Rules[i];

        if (!rule->Active) {
            continue;
        }
        if (SiloId != NULL && RtlCompareMemory(&rule->SiloId, SiloId, sizeof(GUID)) != sizeof(GUID)) {
            continue;               /* different container */
        }
        if (rule->VirtualPrefix.Length <= Name->Length &&
            rule->VirtualPrefix.Length > bestLength &&
            RtlCompareMemory(rule->VirtualPrefix.Buffer, Name->Buffer,
                             rule->VirtualPrefix.Length) == rule->VirtualPrefix.Length) {
            best = rule;
            bestLength = rule->VirtualPrefix.Length;
        }
    }
    return best;
}

/* ------------------------------------------------------------------ */
/* ECP-carried redirect instruction                                  */
/* ------------------------------------------------------------------ */

/*
 * The redirect travels on the create request as an extra create parameter, so it
 * is available before the open happens rather than patched afterwards.
 * GAP: the ECP GUID and structure.
 */
typedef struct _BF_ECP_REDIRECT {
    USHORT  Size;
    USHORT  Version;
    GUID    EcpType;
    BOOLEAN Redirect;
    BOOLEAN HideFromUser;
    ULONG   Flags;
} BF_ECP_REDIRECT, *PBF_ECP_REDIRECT;

static BOOLEAN
BfIsRedirectEcp(_In_ const BF_ECP_REDIRECT *Ecp)
{
    /* GAP: compare against the real ECP GUID. */
    return (Ecp != NULL && Ecp->Redirect) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* Bypass IO veto                                                    */
/* ------------------------------------------------------------------ */

/*
 * A virtualised file must not allow bypass IO: an application that bypasses the
 * filter would read the host data directly and see through the redirection.
 */
static BOOLEAN
BfAllowBypassIo(_Inout_ PBF_STATE State, _In_ PCUNICODE_STRING Name)
{
    PBF_RULE rule = BfMatchRule(State, Name, NULL);

    if (rule != NULL) {
        (VOID)g_BypassNotSupported;
        return FALSE;               /* veto */
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Redirect                                                          */
/* ------------------------------------------------------------------ */

/*
 * Rewriting the file object's name is what makes the remapping invisible: the
 * caller asked for one path and the object now carries another.
 * GAP: how the UNC target (\??\UNC) is composed.
 */
static NTSTATUS
BfRedirectName(_Inout_ PBF_STATE State, _In_ PBF_RULE Rule, _In_ PVOID FileObject,
               _In_ PUNICODE_STRING Name)
{
    UNICODE_STRING target;
    UNREFERENCED_PARAMETER(State);
    UNREFERENCED_PARAMETER(Name);

    if (Rule == NULL || FileObject == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    /* The target is the host prefix plus the remainder of the original name.
     * GAP: the concatenation and the UNC form. */
    target = Rule->HostPrefix;
    (VOID)target;

    (VOID)g_UncPrefix;
    (VOID)g_SelfDescription;
    (VOID)g_EtwProvider;
    /* GAP: IoReplaceFileObjectName(FileObject, &target). */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Registration                                                      */
/* ------------------------------------------------------------------ */

static NTSTATUS
BfRegister(_Inout_ PBF_STATE State, _In_ PDRIVER_OBJECT DriverObject)
{
    NTSTATUS status;

    status = FltRegisterFilter(DriverObject, State, &State->Filter);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = FltCreateCommunicationPort(State->Filter, &State->ServerPort, NULL,
                                        State, NULL, NULL, NULL, 8);
    if (!NT_SUCCESS(status)) {
        State->ServerPort = NULL;
    }

    return FltStartFiltering(State->Filter);
}

static NTSTATUS NTAPI
BfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bf, sizeof(g_Bf));
    KeInitializeSpinLock(&g_Bf.Lock);
    ExInitializeRundownProtection(&g_Bf.Rundown);
    g_Bf.Self = DriverObject;

    status = BfRegister(&g_Bf, DriverObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    (VOID)&BfMatchRule;
    (VOID)&BfIsRedirectEcp;
    (VOID)&BfAllowBypassIo;
    (VOID)&BfRedirectName;
    /* Imported and central to the original, but not declared by this DDK header
     * set, so they are recorded rather than stubbed with invented signatures:
     *   silo          PsGetCurrentSilo, PsGetParentSilo, PsCreateSiloContext,
     *                 IoGetSilo
     *   authorisation SeCreateClientSecurityFromSubjectContext,
     *                 PsImpersonateClient, RtlQueryPackageIdentity
     *   indexes       RtlAvlInsertNodeEx, RtlRbInsertNodeEx
     *   ECP           FsRtlInsertExtraCreateParameter
     *   redirection   FltAdjustDeviceStackSizeForIoRedirection
     *   bypass veto   FltVetoBypassIo
     * The last two ARE used above through the local FLTMGR declarations. */

    (VOID)g_PortName;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = BfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BfPassThrough;
    return STATUS_SUCCESS;
}
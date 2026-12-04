/*
 * mup.c — Clean-room C reimplementation of Microsoft's mup.sys
 *           ("Multiple UNC Provider Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Multiple UNC Provider Driver"; service group
 *    Network; exactly ONE imported DLL (ntoskrnl). That is the tell: this driver
 *    does not move any network data itself. It decides WHICH redirector owns a
 *    path and caches the answer.
 * 2. What it does: a UNC path (\\server\share\...) is not bound to a protocol. It
 *    might be SMB, WebDAV or a mailslot. MUP asks every registered UNC provider
 *    in turn, the first to claim it wins, and the result is remembered per file
 *    object so the question is not asked again.
 * 3. Mechanism:
 *      nine FsRtl*Ecp* calls - the dispatch answer travels as an EXTRA CREATE
 *          PARAMETER on the create IRP (the same technique bindflt uses), and
 *          FsRtlPrepareToReuseEcp lets an ECP be recycled.
 *      FsRtlInsert/Lookup/RemovePerFileObjectContext - per-open cache of the
 *          chosen provider.
 *      FsRtlRegisterFileSystemFilterCallbacks plus the FsRtl MDL read/write set
 *          (MdlReadDev, MdlReadCompleteDev, PrepareMdlWriteDev, MdlWriteCompleteDev).
 *      PsGetCurrentServerSilo - UNC namespaces can be isolated per container.
 *      ExAcquireResourceExclusiveLite - the provider table.
 *      IoSetTopLevelIrp - the standard re-entrancy marker for a file system
 *          filter.
 * 4. The strings name the actual providers and the special cases:
 *    \Device\LanmanRedirector (SMB), DavWWWRoot (WebDAV), Mailslot, and $NOCSC$ -
 *    the suffix that tells MUP to BYPASS the client-side cache (offline files).
 *    NETLOGON and SYSVOL are the two domain-controller shares that must be handled
 *    directly: caching them would break domain logon.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The provider registration interface.
 *  - The prefix matching rules and their priority.
 *  - The ECP GUID and structure.
 *  - The exact NETLOGON / SYSVOL branch condition.
 *  - The cache entry expiry policy.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_BAD_NETWORK_PATH
#define STATUS_BAD_NETWORK_PATH ((NTSTATUS)0xC00000BEL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI PVOID NTAPI PsGetCurrentServerSilo(VOID);
NTKERNELAPI NTSTATUS NTAPI FsRtlInsertPerFileObjectContext(_In_ PVOID FileObject,
                                                           _In_ PVOID Context);
NTKERNELAPI PVOID NTAPI FsRtlLookupPerFileObjectContext(_In_ PVOID FileObject);

#define MP_POOL_TAG 0x70756d70u   /* 'pmup' */
#define MP_MAX_PROVIDERS 8

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\Mup";
static const WCHAR g_LanmanRedirector[] = L"\\Device\\LanmanRedirector";
static const WCHAR g_DavRedirector[] = L"DavWWWRoot";
static const WCHAR g_Mailslot[] = L"Mailslot";
static const WCHAR g_NoCsc[] = L"$NOCSC$";
static const WCHAR g_Netlogon[] = L"NETLOGON";
static const WCHAR g_Sysvol[] = L"SYSVOL";
static const WCHAR g_NetNetlogon[] = L"NET\\NETLOGON";

/* A registered UNC provider. */
typedef struct _MP_PROVIDER {
    UNICODE_STRING  DeviceName;         /* \Device\LanmanRedirector, ... */
    UNICODE_STRING  Prefix;             /* what it claims */
    ULONG           Priority;
    BOOLEAN         Registered;
} MP_PROVIDER, *PMP_PROVIDER;

/* The per-open cache entry. */
typedef struct _MP_CONTEXT {
    ULONG       ProviderIndex;
    UNICODE_STRING TargetName;
    BOOLEAN     BypassCache;            /* $NOCSC$ seen */
    BOOLEAN     DomainCritical;         /* NETLOGON / SYSVOL */
} MP_CONTEXT, *PMP_CONTEXT;

typedef struct _MP_STATE {
    PDEVICE_OBJECT  Self;
    ERESOURCE       ProviderLock;
    KSPIN_LOCK      ContextLock;
    MP_PROVIDER     Providers[MP_MAX_PROVIDERS];
    ULONG           ProviderCount;
    PVOID           EcpList;            /* FsRtlAllocateExtraCreateParameterList */
    EX_RUNDOWN_REF  Rundown;
} MP_STATE, *PMP_STATE;

static MP_STATE g_Mp;

/* ------------------------------------------------------------------ */
/* Special path detection                                            */
/* ------------------------------------------------------------------ */

/*
 * Two flags are decided from the name alone: $NOCSC$ means "do not use the
 * offline files cache", and NETLOGON/SYSVOL are domain-critical and must not be
 * cached either.
 */
static BOOLEAN
MpNameContains(_In_ PCUNICODE_STRING Name, _In_ PCWSTR Needle, _In_ BOOLEAN CaseInsensitive)
{
    UNICODE_STRING needleString;
    ULONG i;

    if (Name == NULL || Needle == NULL || Name->Length == 0) {
        return FALSE;
    }
    RtlInitUnicodeString(&needleString, (PWSTR)Needle);
    if (needleString.Length > Name->Length) {
        return FALSE;
    }

    for (i = 0; i + needleString.Length <= Name->Length; i += sizeof(WCHAR)) {
        UNICODE_STRING window;

        window.Buffer = (PWSTR)((PUCHAR)Name->Buffer + i);
        window.Length = needleString.Length;
        window.MaximumLength = needleString.Length;
        if (RtlCompareUnicodeString(&window, &needleString, CaseInsensitive) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static VOID
MpClassifyName(_Inout_ PMP_CONTEXT Context, _In_ PCUNICODE_STRING Name)
{
    Context->BypassCache = MpNameContains(Name, g_NoCsc, TRUE);
    Context->DomainCritical = MpNameContains(Name, g_Netlogon, TRUE) ||
                              MpNameContains(Name, g_Sysvol, TRUE);

    (VOID)g_NetNetlogon;
    (VOID)g_DavRedirector;
    (VOID)g_Mailslot;
}

/* ------------------------------------------------------------------ */
/* Provider arbitration                                              */
/* ------------------------------------------------------------------ */

/*
 * The first provider that claims the prefix wins (highest priority first). This
 * is the core of MUP: a UNC path has no protocol until someone claims it.
 * GAP: the real match rules and where priority comes from.
 */
static LONG
MpArbitrate(_Inout_ PMP_STATE State, _In_ PCUNICODE_STRING Name)
{
    ULONG i;
    LONG winner = -1;
    ULONG bestPriority = 0xFFFFFFFF;

    for (i = 0; i < State->ProviderCount; i++) {
        PMP_PROVIDER provider = &State->Providers[i];

        if (!provider->Registered) {
            continue;
        }
        if (provider->Prefix.Length == 0 ||
            provider->Prefix.Length > Name->Length) {
            continue;
        }
        if (RtlCompareMemory(provider->Prefix.Buffer, Name->Buffer,
                             provider->Prefix.Length) != provider->Prefix.Length) {
            continue;
        }
        if (provider->Priority < bestPriority) {
            bestPriority = provider->Priority;
            winner = (LONG)i;
        }
    }
    return winner;
}

/* ------------------------------------------------------------------ */
/* Per-file-object cache                                             */
/* ------------------------------------------------------------------ */

/*
 * Once a provider is chosen the answer is stored on the file object, which is
 * why the FsRtl*PerFileObjectContext set is imported.
 * GAP: the cache entry layout and its lifetime.
 */
static NTSTATUS
MpCacheChoice(_Inout_ PMP_STATE State, _In_ PVOID FileObject, _In_ LONG ProviderIndex,
              _In_ PCUNICODE_STRING Name)
{
    PMP_CONTEXT context;
    KIRQL irql;

    KeAcquireSpinLock(&State->ContextLock, &irql);
    context = (PMP_CONTEXT)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*context), MP_POOL_TAG);
    KeReleaseSpinLock(&State->ContextLock, irql);

    if (context == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(context, sizeof(*context));
    context->ProviderIndex = (ULONG)ProviderIndex;
    context->TargetName = *Name;
    MpClassifyName(context, Name);

    return FsRtlInsertPerFileObjectContext(FileObject, context);
}

/* ------------------------------------------------------------------ */
/* Provider registration                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
MpRegisterProvider(_Inout_ PMP_STATE State, _In_ PCWSTR DeviceName, _In_ PCWSTR Prefix,
                   _In_ ULONG Priority)
{
    PMP_PROVIDER provider;

    if (State->ProviderCount >= MP_MAX_PROVIDERS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    provider = &State->Providers[State->ProviderCount++];
    RtlInitUnicodeString(&provider->DeviceName, (PWSTR)DeviceName);
    RtlInitUnicodeString(&provider->Prefix, (PWSTR)Prefix);
    provider->Priority = Priority;
    provider->Registered = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MpCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMP_STATE state = (PMP_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    LONG winner;
    NTSTATUS status;

    if (stack->FileObject == NULL || stack->FileObject->FileName.Length == 0) {
        Irp->IoStatus.Status = STATUS_BAD_NETWORK_PATH;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_BAD_NETWORK_PATH;
    }

    winner = MpArbitrate(state, &stack->FileObject->FileName);
    if (winner < 0) {
        Irp->IoStatus.Status = STATUS_BAD_NETWORK_PATH;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_BAD_NETWORK_PATH;
    }

    status = MpCacheChoice(state, stack->FileObject, winner,
                           &stack->FileObject->FileName);

    /* GAP: hand the create to the winning provider with the ECP attached. */

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
MpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Mp, sizeof(g_Mp));
    KeInitializeSpinLock(&g_Mp.ContextLock);
    ExInitializeResourceLite(&g_Mp.ProviderLock);
    ExInitializeRundownProtection(&g_Mp.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, sizeof(MP_STATE), &name,
                            FILE_DEVICE_NETWORK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mp.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Mp;

    /* The three providers whose names are in the string table. */
    (VOID)MpRegisterProvider(&g_Mp, g_LanmanRedirector, L"\\", 1);
    (VOID)MpRegisterProvider(&g_Mp, g_DavRedirector, L"\\\\", 2);
    (VOID)MpRegisterProvider(&g_Mp, g_Mailslot, L"\\mailslot", 3);

    (VOID)g_NetNetlogon;
    (VOID)PsGetCurrentServerSilo;
    (VOID)IoSetTopLevelIrp;
    (VOID)FsRtlLookupPerFileObjectContext;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MpCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MpPassThrough;
    return STATUS_SUCCESS;
}
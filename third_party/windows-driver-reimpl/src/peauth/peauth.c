/*
 * peauth.c — Clean-room C reimplementation of Microsoft's PEAuth.sys
 *              ("Protected Environment Authentication and Authorization Exporter", 852 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription truncated; five DLLs - ntoskrnl, CI.dll, NETIO, cng and WDFLDR. Strings include three SDDLs, one of them naming a capability
 *    SID of the S-1-15-3 form.
 * 2. PE means Protected Environment, and this is Windows' DRM anchor - PlayReady and the Protected Media Path. Its job is to ensure protected content is
 *    decrypted only inside processes it has authorised, so it is the kernel-side arbiter of who may play.
 * 3. The capability SID is the most modern principal in this project. Five kinds now appear: Everyone and IU/UD, then service accounts LS and RC, then
 *    full service SIDs (S-1-5-80), then SYSTEM alone, and now a capability SID from S-1-15-3. From broadest to finest-grained, and the finest is the one
 *    that names a single ability rather than an identity.
 * 4. The ACL is deliberately loose - Everyone and All Application Packages in addition to the capability holder - because the protection is not "who may
 *    talk to the driver" but "what the driver will grant". Any application may ask; only the qualifying ones receive. Two layers: a coarse gate and a fine
 *    internal arbiter.
 * 5. Three SDDLs exist because there are three protected resources - a read-write data device, a full-control administrative device, and a file or key
 *    whose principal set is different again, the only place Restricted Code appears.
 * 6. CI.dll is the crux. DRM rests entirely on "a trusted process really is untrusted-free", so the caller's code integrity must be verified: has the binary
 *    been modified, has anything been injected. This project has seen ci used for signatures and for ucpd's policy; here it decides DRM authorisation,
 *    which is a different job - not "is this signed" but "is this still the thing that was signed".
 * 7. DebCred.bin is almost certainly a debug credential for development and test modes, and NETIO is there because PlayReady acquires licences over the
 *    network even though the decisions are made in user mode.
 * 8. The trust chain now has five dimensions in this project: boot via tpm, code via ci, virtualisation via VTLs, storage via EhStorClass - and DRM here.
 *    DRM is the only one built from the CONTENT OWNER's point of view rather than the user's or the enterprise's, and that difference in whose interests
 *    are being served is worth recording, because it is unique in this project.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The authorisation conditions.
 *  - The user-mode interface.
 *  - The licence protocol.
 *  - The debug credential format.
 *  - The protected process mechanism.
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

#define PE_POOL_TAG 0x74616570u   /* 'peat' */
#define PE_MAX_CLIENTS 4

/* Observed strings: three protected resources, so three ACLs. */
static const WCHAR g_DeviceName[] = L"\\Device\\PEAuth";
static const WCHAR g_DosName[] = L"\\DosDevices\\PEAuth";
static const WCHAR g_SddlReadWrite[] =
    L"D:P(A;;GRGW;;;WD)(A;;GRGW;;;AC)(A;;GRGW;;;S-1-15-3-1024-1692970155-4054893335-185714091-3362601943-3526593181-1159816984-2199008581-497492991)";
static const WCHAR g_SddlFullControl[] =
    L"D:P(A;;GA;;;WD)(A;;GA;;;AC)(A;;GA;;;S-1-15-3-1024-1692970155-4054893335-185714091-3362601943-3526593181-1159816984-2199008581-497492991)";
static const WCHAR g_SddlFile[] = L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)";
static const WCHAR g_ServiceKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\PEAuth";
static const WCHAR g_ValueOptions[] = L"Options";
static const WCHAR g_ValueDataPath[] = L"DataPath";
static const WCHAR g_DebugCred[] = L"\\DebCred.bin";
static const WCHAR g_CapabilitySid[] =
    L"S-1-15-3-1024-1692970155-4054893335-185714091-3362601943-3526593181-1159816984-2199008581-497492991";

/* Why a process is asking for protected content. */
typedef enum _PE_PURPOSE {
    PePurposePlayback = 0,          /* ordinary playback of protected media */
    PePurposeAdministration,        /* managing the environment */
    PePurposeDebug                  /* a development credential is in play */
} PE_PURPOSE;

/* A process asking to join the protected environment. */
typedef struct _PE_CLIENT {
    ULONG       ClientId;
    PE_PURPOSE  Purpose;
    ULONG64     CapabilityId;       /* the S-1-15-3 ability, not an identity */
    BOOLEAN     CodeIntact;         /* CI.dll said the binary is what was signed */
    BOOLEAN     ProtectedProcess;   /* cannot be injected into */
    BOOLEAN     Authorized;
    ULONG       Grants;
    ULONG       Denials;
} PE_CLIENT, *PPE_CLIENT;

typedef struct _PE_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PE_CLIENT       Clients[PE_MAX_CLIENTS];
    ULONG           ClientCount;
    ULONG           Requests;
    ULONG           CiRejections;       /* modified binary: the DRM chain is broken here */
    ULONG           InjectionRejections;
    ULONG           LicenceFetches;
    ULONG           DebugGrants;
    BOOLEAN         DebugMode;
    EX_RUNDOWN_REF  Rundown;
} PE_STATE, *PPE_STATE;

static PE_STATE g_Pe;

/* ------------------------------------------------------------------ */
/* Authorisation                                                     */
/* ------------------------------------------------------------------ */

/*
 * The ACL only decides who may ask. The decision itself is here, and it rests on two facts: the binary is unchanged as verified by CI.dll, and the process
 * cannot be injected into. Both must hold, because DRM's whole claim is that the player is what the content owner trusted.
 * GAP: the CI verification call and the protected-process check.
 */
static NTSTATUS
PeAuthorise(_Inout_ PPE_STATE State, _In_ ULONG ClientId, _In_ BOOLEAN CodeIntact,
            _In_ BOOLEAN IsProtectedProcess, _In_ PE_PURPOSE Purpose)
{
    ULONG i;

    State->Requests++;

    for (i = 0; i < State->ClientCount; i++) {
        PPE_CLIENT client = &State->Clients[i];

        if (client->ClientId != ClientId) {
            continue;
        }
        client->Purpose = Purpose;

        if (!CodeIntact) {
            /* The binary changed after signing: nothing downstream can be trusted. */
            State->CiRejections++;
            client->Denials++;
            return STATUS_ACCESS_DENIED;
        }
        if (!IsProtectedProcess) {
            /* Without injection protection, another process could steal the keys. */
            State->InjectionRejections++;
            client->Denials++;
            return STATUS_ACCESS_DENIED;
        }
        if (Purpose == PePurposeDebug && !State->DebugMode) {
            return STATUS_ACCESS_DENIED;    /* debug credentials need debug mode */
        }
        if (Purpose == PePurposeDebug) {
            State->DebugGrants++;
            (VOID)g_DebugCred;
        }

        client->CodeIntact = TRUE;
        client->ProtectedProcess = TRUE;
        client->Authorized = TRUE;
        client->Grants++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
PeRegisterClient(_Inout_ PPE_STATE State, _In_ ULONG64 CapabilityId, _Out_ PULONG ClientId)
{
    KIRQL irql;
    PPE_CLIENT client;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ClientCount >= PE_MAX_CLIENTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    client = &State->Clients[State->ClientCount++];
    RtlZeroMemory(client, sizeof(*client));
    client->ClientId = State->ClientCount;
    client->CapabilityId = CapabilityId;
    *ClientId = client->ClientId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_DeviceName;
    (VOID)g_DosName;
    (VOID)g_SddlReadWrite;
    (VOID)g_SddlFullControl;
    (VOID)g_SddlFile;
    (VOID)g_ServiceKey;
    (VOID)g_ValueOptions;
    (VOID)g_ValueDataPath;
    (VOID)g_CapabilitySid;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Licences                                                          */
/* ------------------------------------------------------------------ */

/*
 * The licence itself comes over the network, which is why NETIO is imported - but the decision about who may use it stays here.
 */
static NTSTATUS
PeFetchLicence(_Inout_ PPE_STATE State, _In_ ULONG ClientId)
{
    ULONG i;

    for (i = 0; i < State->ClientCount; i++) {
        if (State->Clients[i].ClientId != ClientId) {
            continue;
        }
        if (!State->Clients[i].Authorized) {
            return STATUS_ACCESS_DENIED;    /* no authorisation, no licence */
        }
        State->LicenceFetches++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
PePassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING dos;
    ULONG clientId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pe, sizeof(g_Pe));
    KeInitializeSpinLock(&g_Pe.Lock);
    ExInitializeRundownProtection(&g_Pe.Rundown);
    g_Pe.DebugMode = FALSE;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pe.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    /* A capability holder asks: a modified binary is refused, an unprotected process is refused, an intact protected one is granted. */
    (VOID)PeRegisterClient(&g_Pe, 1024, &clientId);
    (VOID)PeAuthorise(&g_Pe, clientId, FALSE, TRUE, PePurposePlayback);    /* CI rejected */
    (VOID)PeAuthorise(&g_Pe, clientId, TRUE, FALSE, PePurposePlayback);    /* injectable */
    (VOID)PeAuthorise(&g_Pe, clientId, TRUE, TRUE, PePurposePlayback);     /* granted */
    (VOID)PeFetchLicence(&g_Pe, clientId);

    /* The CI verification, the protected-process check, the licence protocol and the user-mode interface are GAPs: the PlayReady headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PePassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PePassThrough;
    return STATUS_SUCCESS;
}
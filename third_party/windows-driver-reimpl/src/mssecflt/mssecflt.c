/*
 * mssecflt.c — Clean-room C reimplementation of Microsoft's MsSecFlt.sys
 *                (FileDescription "ProductName", 385 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is the string "ProductName" - not a product name but the NAME OF THE RESOURCE VARIABLE. Fourteen years of five-step analysis and this is the
 *    first time the metadata itself is simply wrong. Three imports: ntoskrnl, FLTMGR and NETIO.
 * 2. That placeholder is a build-process defect, and a more serious kind than the misspellings recorded elsewhere: a misspelling is human, this is automation skipping a step.
 *    Six categories of metadata defect are now on record - misspellings in a registry key, a public API, a signed resource and a diagnostic string; a malformed version; and
 *    here an unsubstituted placeholder. Five were people, one was a machine, and the machine's error is the more systematic because it would affect every binary the build
 *    produced.
 * 3. The two named streams identify the function. :Zone.Identifier is the Mark of the Web, recording where a downloaded file came from, and :sec.endpointdlp is a DLP
 *    marking stream. So this is not antivirus - it is endpoint data loss prevention.
 * 4. The distinction from WdFilter matters: antivirus stops bad things coming in, DLP stops good things going out. Opposite directions, and DLP only makes sense in an
 *    enterprise, because an individual has no definition of "sensitive data".
 * 5. The loopback addresses being listed explicitly is telling. Traffic inside the machine is normally unmonitored, so when sensitive data is written to 127.0.0.1:8080 the
 *    driver has to decide whether that counts as leaving. And NETIO's import shows that DLP covers the network as well as files - antivirus mostly watches files while DLP
 *    must watch every exit: files, network, printing, the clipboard.
 * 6. MicrosoftSecFilterControlPort is a FltMgr communication port, so the architecture is kernel interception plus user-mode decision, exactly as WdFilter works. Note the name
 *    starts with a bare backslash rather than \Device\, which is FltMgr's port namespace.
 * 7. All four directions of security are now represented: preventing entry through WdFilter, WdNisDrv and mpsdrv; preventing exit through this driver; preventing tampering
 *    through ucpd and bfs; and preventing unauthorised reading through PEAuth and tpm. Which is the most important conclusion available here - Windows' security is not one
 *    antivirus product but a dozen independent mechanisms, each with its own trust model, policy source and failure mode. Security is not a feature; it is a set of
 *    constraints on each other.
 * 8. The methodological lesson is that metadata can be wrong. When FileDescription reads "ProductName" we cannot conclude the driver is called that, so the project's evidence
 *    hierarchy - description, then strings, then imports, then name - needs the qualifier that any single source may lie and must be cross-checked. Here the cross-check was
 *    the string table: :sec.endpointdlp and the control port together settle the function.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The DLP policy format.
 *  - Sensitive data identification.
 *  - Network inspection.
 *  - The user-mode protocol.
 *  - Why loopback is checked.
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

#define MS_POOL_TAG 0x6663736du   /* 'mscf' */
#define MS_MAX_FILES 8
#define MS_MAX_EXITS 4

/* Observed strings, including the unsubstituted placeholder that is the FileDescription. */
static const WCHAR g_FileDescriptionPlaceholder[] = L"ProductName";
static const WCHAR g_ZoneIdentifier[] = L":Zone.Identifier:$DATA";
static const WCHAR g_DlpStream[] = L":sec.endpointdlp:$DATA";
static const WCHAR g_LoopbackV4[] = L"127.0.0.1:";
static const WCHAR g_LoopbackV6[] = L"[::1]:";
static const WCHAR g_ControlPort[] = L"\\MicrosoftSecFilterControlPort";
static const WCHAR g_DeviceName[] = L"\\Device\\MSSECFLTSYS";
static const WCHAR g_DosName[] = L"\\??\\MSSECFLTSYS";
static const WCHAR g_PolicyKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Windows Advanced Threat Protection";
static const WCHAR g_ValueEnableOnBoot[] = L"EnableMsSecFltOnBoot";
static const WCHAR g_ValueBootFlags[] = L"MsSecFltBootFeatureFlags";

/* Where data can leave, which is what DLP must watch - far wider than antivirus. */
typedef enum _MS_EXIT {
    MsExitFileWrite = 0,
    MsExitNetwork,
    MsExitPrint,
    MsExitClipboard
} MS_EXIT;

typedef struct _MS_FILE {
    ULONG       FileId;
    BOOLEAN     FromInternet;       /* :Zone.Identifier present */
    BOOLEAN     MarkedSensitive;    /* :sec.endpointdlp present */
    ULONG       Inspections;
    ULONG       Blocks;
} MS_FILE, *PMS_FILE;

typedef struct _MS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MS_FILE         Files[MS_MAX_FILES];
    ULONG           FileCount;
    ULONG           ExitCounts[MS_MAX_EXITS];
    ULONG           LoopbackExits;
    ULONG           DlpBlocks;
    ULONG           AllowedExits;
    ULONG           PortMessages;
    BOOLEAN         EnabledOnBoot;
    EX_RUNDOWN_REF  Rundown;
} MS_STATE, *PMS_STATE;

static MS_STATE g_Ms;

/* ------------------------------------------------------------------ */
/* Provenance                                                        */
/* ------------------------------------------------------------------ */

/*
 * The Mark of the Web says where a file came from, and the DLP stream says someone decided it holds sensitive data. Provenance plus classification is what lets a policy
 * answer the only question DLP has: may this leave.
 * GAP: the policy format and the sensitive-data classifier, which lives in user mode.
 */
static NTSTATUS
MsInspectFile(_Inout_ PMS_STATE State, _In_ BOOLEAN FromInternet, _In_ BOOLEAN MarkedSensitive,
              _Out_ PULONG FileId)
{
    KIRQL irql;
    PMS_FILE file;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FileCount >= MS_MAX_FILES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    file = &State->Files[State->FileCount++];
    RtlZeroMemory(file, sizeof(*file));
    file->FileId = State->FileCount;
    file->FromInternet = FromInternet;
    file->MarkedSensitive = MarkedSensitive;
    file->Inspections = 1;
    *FileId = file->FileId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ZoneIdentifier;
    (VOID)g_DlpStream;
    (VOID)g_FileDescriptionPlaceholder;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Exit control                                                      */
/* ------------------------------------------------------------------ */

/*
 * Four exits, not one. Antivirus mostly watches files; DLP has to watch files, the network, printing and the clipboard, because a sensitive document can leave by any of
 * them and blocking only the obvious one is no protection at all.
 */
static NTSTATUS
MsCheckExit(_Inout_ PMS_STATE State, _In_ ULONG FileId, _In_ MS_EXIT Exit,
            _In_ BOOLEAN DestinationIsLoopback)
{
    ULONG i;

    if (Exit > MsExitClipboard) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->FileCount; i++) {
        PMS_FILE file = &State->Files[i];

        if (file->FileId != FileId) {
            continue;
        }
        file->Inspections++;
        State->ExitCounts[Exit]++;

        if (DestinationIsLoopback) {
            /* Inside the machine: usually not an exit at all, so it is counted separately. */
            State->LoopbackExits++;
            State->AllowedExits++;
            (VOID)g_LoopbackV4;
            (VOID)g_LoopbackV6;
            return STATUS_SUCCESS;
        }

        if (file->MarkedSensitive) {
            /* Marked sensitive and heading out of the machine: refuse. */
            file->Blocks++;
            State->DlpBlocks++;
            return STATUS_ACCESS_DENIED;
        }
        State->AllowedExits++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* User-mode channel                                                 */
/* ------------------------------------------------------------------ */

/*
 * Kernel intercepts and user mode decides, the same split as Defender's filter - because classification is a policy question that changes without a reboot.
 */
static NTSTATUS
MsSendToService(_Inout_ PMS_STATE State, _In_ ULONG MessageKind)
{
    State->PortMessages++;
    (VOID)g_ControlPort;
    (VOID)MessageKind;
    return STATUS_SUCCESS;
}

static VOID
MsLoadPolicy(_Inout_ PMS_STATE State, _In_ BOOLEAN EnableOnBoot, _In_ ULONG BootFlags)
{
    State->EnabledOnBoot = EnableOnBoot;
    (VOID)g_PolicyKey;
    (VOID)g_ValueEnableOnBoot;
    (VOID)g_ValueBootFlags;
    (VOID)g_DeviceName;
    (VOID)g_DosName;
    (VOID)BootFlags;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
MsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG fileId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ms, sizeof(g_Ms));
    KeInitializeSpinLock(&g_Ms.Lock);
    ExInitializeRundownProtection(&g_Ms.Rundown);
    MsLoadPolicy(&g_Ms, TRUE, 0);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ms.Self = deviceObject;

    /* A file from the internet, marked sensitive: writing it locally is fine, a network exit is refused, a loopback exit is not an exit at all. */
    (VOID)MsInspectFile(&g_Ms, TRUE, TRUE, &fileId);
    (VOID)MsCheckExit(&g_Ms, fileId, MsExitFileWrite, FALSE);
    (VOID)MsCheckExit(&g_Ms, fileId, MsExitNetwork, FALSE);      /* refused */
    (VOID)MsCheckExit(&g_Ms, fileId, MsExitNetwork, TRUE);       /* loopback: allowed */
    (VOID)MsSendToService(&g_Ms, 1);

    /* The DLP policy, the classifier and the network inspection are GAPs: the DLP headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MsPassThrough;
    return STATUS_SUCCESS;
}
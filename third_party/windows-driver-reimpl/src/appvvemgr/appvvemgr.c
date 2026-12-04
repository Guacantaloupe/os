/*
 * appvvemgr.c — Clean-room C reimplementation of Microsoft's AppvVemgr.sys
 *                 ("Microsoft Application Virtualization VE Manager Driver", 213 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Application Virtualization VE Manager Driver"; two DLLs - ntoskrnl and FLTMGR, so a minifilter.
 *    Strings include the Packages and Groups configuration keys, CopyOnWriteMappings, and Source/Target pairs for volume, long name and
 *    short name.
 * 2. VE means Virtual Environment. App-V has two kernel drivers and they divide the work: AppvStrm (round 298) fetches files on demand,
 *    this one decides what is VISIBLE to what. One deals in fetching, the other in presentation, and both are minifilters.
 * 3. Packages and Groups are the model. By default every App-V package is isolated from every other, so an application in package A
 *    cannot see package B's files - but a plugin genuinely needs its host's files, so packages may be placed in a Connection Group.
 *    Groups is the record of who may see whom: isolation with a configurable boundary.
 * 4. CopyOnWriteMappings is the key mechanism. A virtual package is immutable, or it could not be verified, yet applications write - config,
 *    cache, logs. So reads come straight from the read-only package and writes are redirected elsewhere. That is exactly luafv's trick for
 *    failed UAC writes and wcifs's for container layers - three write-redirection schemes, three triggers, one idea.
 * 5. The Source and Target fields describe a mapping completely: which volume to which volume, because a package may live anywhere, plus
 *    long and SHORT names - and the short name appears again, echoing AppvStrm's "could not set short name". Both App-V drivers bend over
 *    backwards for 8.3 names because virtual package paths are long and old applications only know short ones.
 * 6. The connection group is an interesting middle ground between full isolation and full sharing. Full sharing is the traditional
 *    install and invites DLL hell; full isolation breaks plugins; a group is "isolated by default, together when needed". Adjustable
 *    isolation granularity, the same instinct as wcifs's shared container layers. The cost is that the driver must consult the
 *    visibility table on every file access.
 * 7. Where the policy lives is worth contrasting with ucpd (round 302). ucpd hard-codes its list INTO the driver, because it must not be
 *    tampered with. This driver reads Packages and Groups from the registry under HKLM\SOFTWARE\Microsoft\AppV\MAV, because what is
 *    packaged and how it is grouped is an administrator's decision that changes over time. Same kind of question - who is allowed to do
 *    what - and opposite storage choices, each matching its threat model.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The connection group matching logic.
 *  - The copy-on-write implementation.
 *  - The reparse point format.
 *  - How it cooperates with AppvStrm.
 *  - User configuration precedence.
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

#define VG_POOL_TAG 0x65766d61u   /* 'amve' */
#define VG_MAX_PACKAGES 8
#define VG_MAX_GROUPS 4

/* Observed strings: policy lives in the registry because an administrator decides it. */
static const WCHAR g_PackagesKey[] =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\AppV\\MAV\\Configuration\\Packages";
static const WCHAR g_GroupsKey[] =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\AppV\\MAV\\Configuration\\Groups";
static const WCHAR g_ValueCopyOnWrite[] = L"CopyOnWriteMappings";
static const WCHAR g_ValueSourceVolume[] = L"SourceVolumeName";
static const WCHAR g_ValueTargetVolume[] = L"TargetVolumeName";
static const WCHAR g_ValueSourceLong[] = L"SourceLongName";
static const WCHAR g_ValueSourceShort[] = L"SourceShortName";
static const WCHAR g_ValueTargetLong[] = L"TargetLongName";
static const WCHAR g_ValueTargetShort[] = L"TargetShortName";
static const WCHAR g_ValueUserConfigEx[] = L"UserConfigEx";

typedef struct _VG_PACKAGE {
    ULONG       PackageId;
    ULONG       GroupId;            /* zero means isolated */
    ULONG       Reads;
    ULONG       RedirectedWrites;
    BOOLEAN     Loaded;
} VG_PACKAGE, *PVG_PACKAGE;

/* A copy-on-write mapping: reads from the source, writes to the target. */
typedef struct _VG_MAPPING {
    ULONG       MappingId;
    WCHAR       SourceVolume;
    WCHAR       TargetVolume;       /* the package may live on any volume */
    ULONG       CopiesCreated;
    BOOLEAN     HasShortName;       /* old applications only know 8.3 names */
    BOOLEAN     Active;
} VG_MAPPING, *PVG_MAPPING;

typedef struct _VG_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VG_PACKAGE      Packages[VG_MAX_PACKAGES];
    ULONG           PackageCount;
    VG_MAPPING      Mappings[VG_MAX_PACKAGES];
    ULONG           MappingCount;
    ULONG           GroupCount;
    ULONG           VisibilityChecks;
    ULONG           Denials;
    BOOLEAN         FilterAttached;
    EX_RUNDOWN_REF  Rundown;
} VG_STATE, *PVG_STATE;

static VG_STATE g_Vg;

/* ------------------------------------------------------------------ */
/* Packages and groups                                               */
/* ------------------------------------------------------------------ */

/*
 * A connection group is adjustable isolation: packages are separate unless an administrator puts them together, which is what lets a
 * plugin see its host's files without letting every package see every other.
 * GAP: the registry read and the group matching.
 */
static NTSTATUS
VgLoadPackage(_Inout_ PVG_STATE State, _In_ ULONG GroupId, _Out_ PULONG PackageId)
{
    KIRQL irql;
    PVG_PACKAGE package;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PackageCount >= VG_MAX_PACKAGES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    package = &State->Packages[State->PackageCount++];
    RtlZeroMemory(package, sizeof(*package));
    package->PackageId = State->PackageCount;
    package->GroupId = GroupId;
    package->Loaded = TRUE;
    if (GroupId != 0) {
        State->GroupCount++;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *PackageId = package->PackageId;
    (VOID)g_PackagesKey;
    (VOID)g_GroupsKey;
    return STATUS_SUCCESS;
}

/*
 * The visibility question that every file access has to answer. Two packages see each other only when they share a non-zero group, which
 * is why the check runs on the hot path and why the cost of a group is real.
 */
static NTSTATUS
VgCheckVisibility(_Inout_ PVG_STATE State, _In_ ULONG RequestingPackage, _In_ ULONG OwnerPackage,
                  _Out_ PBOOLEAN Visible)
{
    PVG_PACKAGE requester = NULL;
    PVG_PACKAGE owner = NULL;
    ULONG i;

    *Visible = FALSE;
    State->VisibilityChecks++;

    for (i = 0; i < State->PackageCount; i++) {
        if (State->Packages[i].PackageId == RequestingPackage) {
            requester = &State->Packages[i];
        }
        if (State->Packages[i].PackageId == OwnerPackage) {
            owner = &State->Packages[i];
        }
    }
    if (requester == NULL || owner == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    if (requester->PackageId == owner->PackageId) {
        *Visible = TRUE;                /* a package always sees its own files */
        return STATUS_SUCCESS;
    }
    if (requester->GroupId != 0 && requester->GroupId == owner->GroupId) {
        *Visible = TRUE;                /* same connection group */
        return STATUS_SUCCESS;
    }

    State->Denials++;                   /* isolated: this is the default and the point */
    return STATUS_ACCESS_DENIED;
}

/* ------------------------------------------------------------------ */
/* Copy on write                                                     */
/* ------------------------------------------------------------------ */

/*
 * Packages are immutable, applications are not. Reads come from the package; writes are redirected to the user's area, and the mapping
 * records source and target volumes because a package may sit on any volume at all.
 * GAP: the reparse point write and the actual redirection.
 */
static NTSTATUS
VgMapWrite(_Inout_ PVG_STATE State, _In_ ULONG PackageId, _In_ WCHAR SourceVolume,
           _In_ WCHAR TargetVolume, _In_ BOOLEAN HasShortName, _Out_ PULONG MappingId)
{
    KIRQL irql;
    PVG_MAPPING mapping;

    if (SourceVolume == 0 || TargetVolume == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->MappingCount >= VG_MAX_PACKAGES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mapping = &State->Mappings[State->MappingCount++];
    RtlZeroMemory(mapping, sizeof(*mapping));
    mapping->MappingId = State->MappingCount;
    mapping->SourceVolume = SourceVolume;
    mapping->TargetVolume = TargetVolume;
    mapping->HasShortName = HasShortName;
    mapping->Active = TRUE;
    State->Packages[PackageId - 1].RedirectedWrites++;
    KeReleaseSpinLock(&State->Lock, irql);

    *MappingId = mapping->MappingId;
    (VOID)g_ValueCopyOnWrite;
    (VOID)g_ValueSourceVolume;
    (VOID)g_ValueTargetVolume;
    (VOID)g_ValueSourceLong;
    (VOID)g_ValueSourceShort;
    (VOID)g_ValueTargetLong;
    (VOID)g_ValueTargetShort;
    (VOID)g_ValueUserConfigEx;
    return STATUS_SUCCESS;
}

static NTSTATUS
VgReadFile(_Inout_ PVG_STATE State, _In_ ULONG PackageId)
{
    ULONG i;

    for (i = 0; i < State->PackageCount; i++) {
        if (State->Packages[i].PackageId != PackageId) {
            continue;
        }
        if (!State->Packages[i].Loaded) {
            return STATUS_UNSUCCESSFUL;
        }
        /* A read never copies: the package is shared and read-only. */
        State->Packages[i].Reads++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VgPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG packageA = 0;
    ULONG packageB = 0;
    ULONG mappingId = 0;
    BOOLEAN visible = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vg, sizeof(g_Vg));
    KeInitializeSpinLock(&g_Vg.Lock);
    ExInitializeRundownProtection(&g_Vg.Rundown);
    g_Vg.FilterAttached = TRUE;         /* GAP: FltRegisterFilter */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vg.Self = deviceObject;

    /* Two packages in group 1: one sees the other; a write is redirected to the user's area. */
    (VOID)VgLoadPackage(&g_Vg, 1, &packageA);
    (VOID)VgLoadPackage(&g_Vg, 1, &packageB);
    (VOID)VgCheckVisibility(&g_Vg, packageA, packageB, &visible);   /* same group: visible */
    (VOID)VgReadFile(&g_Vg, packageA);
    (VOID)VgMapWrite(&g_Vg, packageA, L'C', L'C', TRUE, &mappingId);
    (VOID)VgCheckVisibility(&g_Vg, packageA, 99, &visible);        /* no such package */

    /* The minifilter registration, the registry read and the reparse point writes are GAPs: fltmgr.h is not in this header set, so they
     * are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VgPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VgPassThrough;
    return STATUS_SUCCESS;
}
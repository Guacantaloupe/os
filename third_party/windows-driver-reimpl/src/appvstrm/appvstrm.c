/*
 * appvstrm.c — Clean-room C reimplementation of Microsoft's AppvStrm.sys
 *               ("Microsoft Application Virtualization Streaming Driver", 173 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Application Virtualization Streaming Driver"; two DLLs - ntoskrnl and FLTMGR, so it is a
 *    minifilter. Its string table is the richest in this project: over a hundred complete diagnostic messages, each with a
 *    function name, format arguments and a status code.
 * 2. That verbosity has a reason. App-V is an enterprise product whose failures have to be diagnosable by an IT department, and
 *    it sits on the file system intercepting opens - a fault there means an application will not start at all.
 * 3. App-V packages an application so its files are not local, and this driver implements the "on demand" part: an application
 *    opens a file, the file is not there, the driver contacts the user-mode service, the service fetches the block from a
 *    server, and the I/O continues. The strings call it a STREAM FAULT, and the metaphor is exact - a stream fault is to
 *    files what a page fault is to memory: touch something absent, fill it in, retry.
 * 4. Two communication ports, client-to-server and server-to-client, carry that conversation. Note what this means: the kernel
 *    cannot complete the I/O alone. It intercepts, user mode decides and fetches - the same division as WdNisDrv's reinjection
 *    and dam's callbacks, only more absolute, because if the service dies every App-V application hangs.
 * 5. Two strings define the cost model, and it is deliberate. "The volume is not a local NTFS disk" confines the filter to local
 *    NTFS, and "does not attach automatically... you have to call attach volume" refuses to attach anywhere by default - both
 *    because interception costs something on every open, and paying it machine-wide would slow everything down. Performance cost
 *    paid only where it is needed, the same instinct as storqosflt escalating only suspicious flows.
 * 6. DACLSetter::SetDirectoryDACL is a security boundary: the virtual package directory gets a strict DACL so ordinary users
 *    cannot modify the files that make up the virtual application. Without it, the virtualisation layer would be an injection
 *    path - and setting the DACL makes this driver a security boundary, not merely a loader.
 * 7. Smaller findings worth keeping: the filter cannot detach while files are open, so teardown may demand a reboot; virtual
 *    files are marked with reparse points; and CreateStreamableFile has to set a short name, because old applications demand
 *    8.3 names and virtual package paths are longer - compatibility faked at the file system layer, in the same family as
 *    bthmodem's baud-rate lie.
 * 8. With luafv and wcifs already done, this completes the three-way application and file virtualisation picture here: luafv
 *    redirects WRITES to protect system directories, wcifs merges CONTAINER layers, and this one DEFERS loading. Three
 *    minifilters, all using reparse points, three different problems.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The stream fault flow.
 *  - The port protocol.
 *  - The reparse point format.
 *  - Package location and verification.
 *  - The interface to the App-V service.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define AV_POOL_TAG 0x726d7673u   /* 'svmr' */
#define AV_MAX_VOLUMES 4
#define AV_MAX_FAULTS 8

/* Observed strings: two ports, so the conversation runs both ways. */
static const WCHAR g_ClientServerPort[] = L"\\StrmFltCommunicationClientServerPort";
static const WCHAR g_ServerClientPort[] = L"\\StrmFltCommunicationServerClientPort";
static const WCHAR g_MsgLoaded[] = L"StrmGlobalData::LoadFilter() - Filter driver is loaded.";
static const WCHAR g_MsgNotNtfs[] =
    L"Streaming::StrmInstanceSetup() - Could not attach to volume. The volume is not a local NTFS disk.";
static const WCHAR g_MsgNoAutoAttach[] =
    L"Streaming::StrmInstanceSetup() - Streaming filter does not attach automatically to volumes "
    L"you have to call attach volume.";
static const WCHAR g_ValueDaclSetter[] = L"DACLSetter::SetDirectoryDACL()";

/* A volume the filter has been told to attach to. */
typedef struct _AV_VOLUME {
    ULONG   VolumeIndex;
    WCHAR   DriveLetter;
    BOOLEAN LocalNtfs;              /* the only kind this filter accepts */
    BOOLEAN Attached;               /* never automatic: attach is explicit */
    ULONG   Faults;
} AV_VOLUME, *PAV_VOLUME;

/* One stream fault: the file system's equivalent of a page fault. */
typedef struct _AV_FAULT {
    ULONG       FaultId;
    ULONG       VolumeIndex;
    ULONG64     Offset;
    ULONG       Length;
    BOOLEAN     Resolved;
    BOOLEAN     Cancelled;
    BOOLEAN     ServiceAnswered;
} AV_FAULT, *PAV_FAULT;

typedef struct _AV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AV_VOLUME       Volumes[AV_MAX_VOLUMES];
    ULONG           VolumeCount;
    AV_FAULT        Faults[AV_MAX_FAULTS];
    ULONG           FaultCount;
    ULONG           FaultsRaised;
    ULONG           FaultsResolved;
    ULONG           FaultsCancelled;
    ULONG           AttachRefusals;
    ULONG           DaclsSet;
    BOOLEAN         PortsConnected;     /* without these the kernel cannot finish any I/O */
    EX_RUNDOWN_REF  Rundown;
} AV_STATE, *PAV_STATE;

static AV_STATE g_Av;

/* ------------------------------------------------------------------ */
/* Attach                                                            */
/* ------------------------------------------------------------------ */

/*
 * Two refusals in one place, and both are about cost. A network or removable volume is not local NTFS, so it is rejected outright;
 * and nothing is attached unless asked, because intercepting every open machine-wide would slow everything down. Performance is
 * paid only where it is needed.
 * GAP: FltAttachVolume and the instance setup callback.
 */
static NTSTATUS
AvAttachVolume(_Inout_ PAV_STATE State, _In_ WCHAR DriveLetter, _In_ BOOLEAN IsLocalNtfs,
               _Out_ PULONG VolumeIndex)
{
    KIRQL irql;
    PAV_VOLUME volume;

    if (!IsLocalNtfs) {
        State->AttachRefusals++;
        (VOID)g_MsgNotNtfs;
        return STATUS_NOT_SUPPORTED;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->VolumeCount >= AV_MAX_VOLUMES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    volume = &State->Volumes[State->VolumeCount++];
    RtlZeroMemory(volume, sizeof(*volume));
    volume->VolumeIndex = State->VolumeCount;
    volume->DriveLetter = DriveLetter;
    volume->LocalNtfs = TRUE;
    volume->Attached = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *VolumeIndex = volume->VolumeIndex;
    (VOID)g_MsgNoAutoAttach;
    (VOID)g_MsgLoaded;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Stream fault                                                      */
/* ------------------------------------------------------------------ */

/*
 * A stream fault is a page fault for files: the application asked for bytes that are not on disk, so the request is held while the
 * user-mode service fetches them. Two outcomes matter - resolved, or cancelled because the application gave up - and a cancelled
 * fault is normal, not an error.
 * GAP: the transfer to the service and the reissue of the original I/O.
 */
static NTSTATUS
AvRaiseFault(_Inout_ PAV_STATE State, _In_ ULONG VolumeIndex, _In_ ULONG64 Offset,
             _In_ ULONG Length, _Out_ PULONG FaultId)
{
    KIRQL irql;
    PAV_FAULT fault;

    if (!State->PortsConnected) {
        return STATUS_UNSUCCESSFUL;     /* no service to ask: the I/O cannot be completed at all */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FaultCount >= AV_MAX_FAULTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    fault = &State->Faults[State->FaultCount++];
    RtlZeroMemory(fault, sizeof(*fault));
    fault->FaultId = State->FaultCount;
    fault->VolumeIndex = VolumeIndex;
    fault->Offset = Offset;
    fault->Length = Length;
    State->FaultsRaised++;
    KeReleaseSpinLock(&State->Lock, irql);

    *FaultId = fault->FaultId;
    (VOID)g_ClientServerPort;
    (VOID)g_ServerClientPort;
    return STATUS_SUCCESS;
}

static NTSTATUS
AvResolveFault(_Inout_ PAV_STATE State, _In_ ULONG FaultId, _In_ BOOLEAN Cancelled)
{
    ULONG i;

    for (i = 0; i < State->FaultCount; i++) {
        PAV_FAULT fault = &State->Faults[i];

        if (fault->FaultId != FaultId) {
            continue;
        }
        if (fault->Resolved || fault->Cancelled) {
            return STATUS_UNSUCCESSFUL;     /* already finished */
        }
        if (Cancelled) {
            fault->Cancelled = TRUE;
            State->FaultsCancelled++;       /* the application stopped waiting: normal */
            return STATUS_UNSUCCESSFUL;
        }
        fault->ServiceAnswered = TRUE;
        fault->Resolved = TRUE;
        State->FaultsResolved++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Security                                                          */
/* ------------------------------------------------------------------ */

/*
 * Setting the DACL is what turns this from a loader into a security boundary: without it any user could rewrite the files that
 * make up a virtual application, and the virtualisation layer would become an injection path.
 */
static NTSTATUS
AvSetDirectoryDacl(_Inout_ PAV_STATE State)
{
    /* GAP: the DACL construction and the FltSetInformationFile call. */
    State->DaclsSet++;
    (VOID)g_ValueDaclSetter;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Teardown                                                          */
/* ------------------------------------------------------------------ */

/*
 * A minifilter cannot detach while files under it are open, and with a streaming filter that happens easily - which is why the
 * real message tells the user to reboot.
 */
static NTSTATUS
AvQueryTeardown(_Inout_ PAV_STATE State, _In_ ULONG VolumeIndex)
{
    ULONG i;

    for (i = 0; i < State->VolumeCount; i++) {
        if (State->Volumes[i].VolumeIndex != VolumeIndex) {
            continue;
        }
        if (State->Volumes[i].Faults != 0) {
            return STATUS_UNSUCCESSFUL;     /* files still streaming: a detach would strand them */
        }
        State->Volumes[i].Attached = FALSE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG volumeIndex = 0;
    ULONG faultId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Av, sizeof(g_Av));
    KeInitializeSpinLock(&g_Av.Lock);
    ExInitializeRundownProtection(&g_Av.Rundown);
    g_Av.PortsConnected = TRUE;         /* GAP: FltCreateCommunicationPort twice */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Av.Self = deviceObject;

    /* A network share is refused, a local NTFS volume attaches, then one file fault is fetched and another cancelled. */
    (VOID)AvAttachVolume(&g_Av, L'Z', FALSE, &volumeIndex);
    (VOID)AvAttachVolume(&g_Av, L'C', TRUE, &volumeIndex);
    (VOID)AvRaiseFault(&g_Av, volumeIndex, 0x10000, 4096, &faultId);
    (VOID)AvResolveFault(&g_Av, faultId, FALSE);
    (VOID)AvRaiseFault(&g_Av, volumeIndex, 0x20000, 4096, &faultId);
    (VOID)AvResolveFault(&g_Av, faultId, TRUE);
    (VOID)AvSetDirectoryDacl(&g_Av);
    (VOID)AvQueryTeardown(&g_Av, volumeIndex);   /* would be refused while a file is streaming */

    /* The minifilter registration and the two communication ports are GAPs: fltmgr.h is not in this header set, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AvPassThrough;
    return STATUS_SUCCESS;
}
/*
 * mpsdrv.c — Clean-room C reimplementation of Microsoft's mpsdrv.sys
 *             ("Microsoft Protection Service Driver", 116 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Protection Service Driver"; three DLLs - ntoskrnl, fwpkclnt (the WFP kernel
 *    client) and NDIS.
 * 2. The string table contains full sentences - "Notifies the user.", "Performs logging.", "Allows secondary
 *    connections.", "Initiates deep protocol inspection on the flow.", "Connection-oriented protocol packet
 *    inspection." Those are WFP callout descriptions, one per action a firewall can take. So this driver is the
 *    ACTION layer of Windows Firewall: the WFP framework provides the classification pipeline, mpssvc in user mode
 *    holds the policy, and this file carries the actions out. NDIS is imported because it works at the packet level,
 *    not only the flow level.
 * 3. Two process names appear as strings - filecoauth and sihost - and they are the interesting part. filecoauth is
 *    OneDrive's file sync helper, which has to reach the network BEFORE the user logs in, and sihost is the shell
 *    infrastructure host that delivers notifications. Both need connections that a general policy would block, so
 *    the driver carries exceptions keyed by image name. It is the first name-keyed exception in this project, related
 *    to ipt's IFEO selection but different in kind: that one chooses what to trace, this one carves a hole in a
 *    security policy. General policies have exceptions, and the exceptions live in code as hard-coded names.
 * 4. "Deep protocol inspection" plus "allows secondary connections" describe the same thing precisely: plain packet
 *    filtering sees five tuples, while a stateful firewall has to understand the protocol - FTP's PORT command opens a
 *    REVERSE connection, SIP's SDP declares media ports, HTTP CONNECT tunnels - and only then can it allow the second
 *    connection. That is the whole difference between a packet filter and a stateful firewall.
 * 5. The architectural point is the split between policy and enforcement. Policy lives in mpssvc, a user-mode
 *    service that can be updated and configured through a UI; enforcement lives here, in the kernel, where it cannot
 *    be bypassed. That is the most consequential policy/mechanism split in this project, because it is what makes the
 *    firewall trustworthy: compromising the user-mode service lets an attacker change policy but not add a back door
 *    to the signed driver.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The callout registration and classification.
 *  - Which protocols deep inspection covers.
 *  - How the special-case processes are handled.
 *  - The interface to mpssvc.
 *  - Tracking of secondary connections.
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

#define MP_POOL_TAG 0x7264706du   /* 'mpdr' */
#define MP_MAX_FLOWS 16

/* Observed strings: the callout descriptions. */
static const WCHAR g_ActNotify[] = L"Notifies the user.";
static const WCHAR g_ActLog[] = L"Performs logging.";
static const WCHAR g_ActSecondary[] = L"Allows secondary connections.";
static const WCHAR g_ActDeepInspect[] = L"Initiates deep protocol inspection on the flow.";
static const WCHAR g_ActConnInspect[] = L"Connection-oriented protocol packet inspection.";
static const WCHAR g_DeviceName[] = L"\\Device\\MPS";
static const WCHAR g_DosName[] = L"\\DosDevices\\MpsDevice";

/* The two images the policy has to make an exception for. */
static const WCHAR g_ImageFileCoauth[] = L"filecoauth";
static const WCHAR g_ImageSiHost[] = L"sihost";

/* What a callout can decide. */
typedef enum _MP_VERDICT {
    MpVerdictBlock = 0,
    MpVerdictPermit,
    MpVerdictPermitWithInspection,
    MpVerdictPermitSecondary       /* FTP and SIP style: the follow-up connection is expected */
} MP_VERDICT;

/* A classified flow. */
typedef struct _MP_FLOW {
    ULONG       FlowId;
    ULONG       SourcePort;
    ULONG       DestinationPort;
    ULONG       ProcessId;
    BOOLEAN     InspectDeep;
    BOOLEAN     AllowedSecondary;
    BOOLEAN     IsException;
    MP_VERDICT  Verdict;
} MP_FLOW, *PMP_FLOW;

typedef struct _MP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MP_FLOW         Flows[MP_MAX_FLOWS];
    ULONG           FlowCount;
    ULONG           Classifications;
    ULONG           Notifications;
    ULONG           LogEntries;
    ULONG           SecondaryAllowed;
    ULONG           ExceptionPermits;
    BOOLEAN         CalloutsRegistered;
    EX_RUNDOWN_REF  Rundown;
} MP_STATE, *PMP_STATE;

static MP_STATE g_Mp;

/* ------------------------------------------------------------------ */
/* Exceptions                                                        */
/* ------------------------------------------------------------------ */

/*
 * The exception exists because of timing, not privilege: filecoauth must reach the network before any user has logged
 * in, when no policy could have been chosen, and sihost delivers the notifications that would tell the user about the
 * block. Hard-coding the names is how a general policy admits the cases it cannot express.
 * GAP: how the image is identified for a flow.
 */
static BOOLEAN
MpIsExceptionImage(_In_ PCWSTR ImageName)
{
    ULONG i;

    if (ImageName == NULL) {
        return FALSE;
    }

    for (i = 0; g_ImageFileCoauth[i] != L'\0' && ImageName[i] != L'\0'; i++) {
        if (g_ImageFileCoauth[i] != ImageName[i]) {
            break;
        }
    }
    if (g_ImageFileCoauth[i] == L'\0') {
        return TRUE;
    }

    for (i = 0; g_ImageSiHost[i] != L'\0' && ImageName[i] != L'\0'; i++) {
        if (g_ImageSiHost[i] != ImageName[i]) {
            break;
        }
    }
    return (g_ImageSiHost[i] == L'\0') ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* Classification                                                    */
/* ------------------------------------------------------------------ */

/*
 * The classification walks the actions in order. Deep inspection is what makes the difference between a packet filter
 * and a stateful firewall: FTP's PORT command and SIP's SDP announce a connection the peer will open back, and only a
 * driver that understands the protocol can allow it without opening a hole.
 */
static NTSTATUS
MpClassify(_Inout_ PMP_STATE State, _In_ ULONG FlowId, _In_ ULONG DestinationPort,
           _In_ PCWSTR ImageName, _In_ BOOLEAN PolicyPermits, _Out_ MP_VERDICT* Verdict)
{
    PMP_FLOW flow;
    KIRQL irql;

    State->Classifications++;

    if (MpIsExceptionImage(ImageName)) {
        State->ExceptionPermits++;
        *Verdict = MpVerdictPermit;
        return STATUS_SUCCESS;
    }

    if (!PolicyPermits) {
        *Verdict = MpVerdictBlock;
        /* The block is reported, which is why the notification and logging actions exist. */
        State->Notifications++;
        State->LogEntries++;
        (VOID)g_ActNotify;
        (VOID)g_ActLog;
        return STATUS_SUCCESS;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FlowCount >= MP_MAX_FLOWS) {
        KeReleaseSpinLock(&State->Lock, irql);
        *Verdict = MpVerdictPermit;     /* fail open on table exhaustion, deliberately */
        return STATUS_SUCCESS;
    }
    flow = &State->Flows[State->FlowCount++];
    RtlZeroMemory(flow, sizeof(*flow));
    flow->FlowId = FlowId;
    flow->DestinationPort = DestinationPort;
    flow->Verdict = MpVerdictPermit;

    /* The protocols whose negotiation announces a second connection. */
    if (DestinationPort == 21 /* FTP control */ || DestinationPort == 5060 /* SIP */) {
        flow->InspectDeep = TRUE;
        flow->AllowedSecondary = TRUE;
        State->SecondaryAllowed++;
        *Verdict = MpVerdictPermitSecondary;
    } else if (DestinationPort == 80 || DestinationPort == 443) {
        flow->InspectDeep = TRUE;       /* HTTP tunnel detection */
        *Verdict = MpVerdictPermitWithInspection;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    if (flow->InspectDeep) {
        (VOID)g_ActDeepInspect;
        (VOID)g_ActConnInspect;
        (VOID)g_ActSecondary;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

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
    UNICODE_STRING dos;
    MP_VERDICT verdict = MpVerdictBlock;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mp, sizeof(g_Mp));
    KeInitializeSpinLock(&g_Mp.Lock);
    ExInitializeRundownProtection(&g_Mp.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NAMED_PIPE,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mp.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    /* An FTP control flow that is permitted with a follow-up connection, a blocked flow, and an exception. */
    (VOID)MpClassify(&g_Mp, 1, 21, L"explorer", TRUE, &verdict);
    (VOID)MpClassify(&g_Mp, 2, 445, L"unknown", FALSE, &verdict);
    (VOID)MpClassify(&g_Mp, 3, 443, L"filecoauth", FALSE, &verdict);
    g_Mp.CalloutsRegistered = TRUE;     /* GAP: FwpsCalloutRegister */

    /* The WFP callout registration and the mpssvc interface are GAPs: fwpsk.h and the WFP headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MpPassThrough;
    return STATUS_SUCCESS;
}
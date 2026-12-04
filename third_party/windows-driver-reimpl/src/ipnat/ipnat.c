/*
 * ipnat.c — Clean-room C reimplementation of Microsoft's IPNAT.sys
 *           ("IP Network Address Translator", 256 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "IP Network Address Translator"; six DLLs including WMILIB, cng and fwpkclnt, and 46 strings - among them an SDDL that reaches only SYSTEM.
 * 2. This is the older of two NAT generations in this project: IPNAT from the IP Filter driver era, and winnat from Windows 8 onwards. winnat is a redesign - multiple external
 *    interfaces, port chunking, offload awareness, MSS clamping, sequence hardening and container support - while this is the household router kind.
 * 3. D:P(A;;GA;;;SY) is the strictest ACL in this project: a protected DACL with one entry, SYSTEM full access, nothing else. And that runs against intuition, since old
 *    components are usually looser. The reason is the usage pattern rather than the age - the only legitimate caller is the ICS service, which runs as SYSTEM, so nobody else
 *    needs permission, whereas winnat must let administrators configure it with netsh.
 * 4. IoValidateDeviceIoControlAccess adds a check the SDDL cannot make: a device handle can be inherited by a child process, so the right to open is not the right to control.
 *    Checking per IOCTL is checking per operation, as winnat validates sequence numbers and appid checks every entry point.
 * 5. NoDisplayClass and NoUseClass are WMI qualifiers that hide a class and forbid its use - because a MOF file defines helper classes that are implementation details and must
 *    not appear to clients. Metadata controlling metadata, as $OBSOLETE retires attributes and OverrideParser forces a parser.
 * 6. Three NATs at three positions now appear here: IPNAT in the ICS service for home use, winnat at host level for containers, and vfpext at switch level for Azure tenants. All
 *    translate addresses; what differs is who may configure them, who may use them and who may see them - and position decides the ACL, from SYSTEM-only through administrator to
 *    platform.
 * 7. Less function meant less surface here, which is why the oldest NAT has the tightest door.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The NAT table implementation.
 *  - Port allocation.
 *  - ALG support.
 *  - The WMI class definitions.
 *  - The ICS service protocol.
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

#define IP_POOL_TAG 0x74616e70u   /* 'pnat' */
#define IP_MAX_SESSIONS 8
#define IP_IOCTL_MAP   0x00000001u

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\IPNAT";
static const WCHAR g_ParametersKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\IpNat\\Parameters";
static const WCHAR g_ApiValidateIoControl[] = L"IoValidateDeviceIoControlAccess";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)";   /* the strictest ACL in this project */
static const WCHAR g_ApiConvertSd[] = L"SeConvertStringSecurityDescriptorToSecurityDescriptor";
static const WCHAR g_PropProperties[] = L"Properties";
static const WCHAR g_QualNoDisplay[] = L"NoDisplayClass";
static const WCHAR g_QualNoUse[] = L"NoUseClass";
static const WCHAR g_PropSecurity[] = L"Security";
static const WCHAR g_PropDeviceType[] = L"DeviceType";

/* Who is asking, because the SDDL admits only SYSTEM but a handle can be inherited. */
typedef enum _IP_CALLER {
    IpCallerSystem = 0,             /* the ICS service, the only legitimate user */
    IpCallerAdministrator,          /* may not open the device at all */
    IpCallerUser
} IP_CALLER;

/* A translation entry: what makes a return packet find its way home. */
typedef struct _IP_SESSION {
    ULONG       SessionId;
    ULONG       InternalAddress;
    USHORT      InternalPort;
    USHORT      ExternalPort;
    ULONG       PacketsIn;
    ULONG       PacketsOut;
    ULONG       IoctlRefusals;
    BOOLEAN     Tcp;
    BOOLEAN     Active;
} IP_SESSION, *PIP_SESSION;

typedef struct _IP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IP_SESSION      Sessions[IP_MAX_SESSIONS];
    ULONG           SessionCount;
    ULONG           ExternalAddress;
    USHORT          NextPort;
    ULONG           AclChecks;
    ULONG           IoctlChecks;
    ULONG           WmiClassesHidden;
    ULONG           FirewallNotifications;
    BOOLEAN         DeviceOpened;   /* only SYSTEM ever succeeds */
    EX_RUNDOWN_REF  Rundown;
} IP_STATE, *PIP_STATE;

static IP_STATE g_Ip;

/* ------------------------------------------------------------------ */
/* Access control                                                    */
/* ------------------------------------------------------------------ */

/*
 * One DACL entry, SYSTEM only, and protected so nothing inherits in. The oldest NAT in this project has the tightest door, because the only legitimate caller is the ICS service.
 * GAP: the NAT table and the ALGs.
 */
static NTSTATUS
IpCheckOpen(_Inout_ PIP_STATE State, _In_ IP_CALLER Caller)
{
    State->AclChecks++;

    if (Caller != IpCallerSystem) {
        /* The SDDL admits nobody else, so this is the expected outcome for any other caller. */
        return STATUS_ACCESS_DENIED;
    }
    State->DeviceOpened = TRUE;
    (VOID)g_Sddl;
    (VOID)g_ApiConvertSd;           /* string SDDL becomes a binary descriptor at load */
    return STATUS_SUCCESS;
}

/*
 * An SDDL check happens at OPEN, but a handle can be inherited - so the right to open is not the right to control. This is why the IOCTL itself is validated.
 */
static NTSTATUS
IpValidateIoctl(_Inout_ PIP_STATE State, _In_ IP_CALLER EffectiveCaller, _In_ ULONG IoctlCode)
{
    State->IoctlChecks++;

    if (!State->DeviceOpened) {
        return STATUS_ACCESS_DENIED;    /* never opened, so nothing to control */
    }
    if (EffectiveCaller != IpCallerSystem) {
        /* The inheriting child is less privileged than whoever opened it. */
        return STATUS_ACCESS_DENIED;
    }
    (VOID)g_ApiValidateIoControl;
    (VOID)IoctlCode;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Sessions                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS
IpCreateSession(_Inout_ PIP_STATE State, _In_ ULONG InternalAddress, _In_ USHORT InternalPort,
                _In_ BOOLEAN Tcp, _Out_ PULONG SessionId)
{
    KIRQL irql;
    PIP_SESSION session;

    if (State->ExternalAddress == 0) {
        /* No external address: nothing to translate onto. */
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SessionCount >= IP_MAX_SESSIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    session = &State->Sessions[State->SessionCount++];
    RtlZeroMemory(session, sizeof(*session));
    session->SessionId = State->SessionCount;
    session->InternalAddress = InternalAddress;
    session->InternalPort = InternalPort;
    session->ExternalPort = State->NextPort;    /* this generation hands them out one at a time */
    session->Tcp = Tcp;
    session->Active = TRUE;
    State->NextPort++;
    if (State->NextPort == 0) {
        State->NextPort = 1024;
    }
    *SessionId = session->SessionId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ParametersKey;
    return STATUS_SUCCESS;
}

static NTSTATUS
IpTranslate(_Inout_ PIP_STATE State, _In_ ULONG SessionId, _In_ ULONG Length, _In_ BOOLEAN Inbound)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->SessionCount; i++) {
        PIP_SESSION session = &State->Sessions[i];

        if (session->SessionId != SessionId || !session->Active) {
            continue;
        }
        if (Inbound) {
            session->PacketsIn++;
        } else {
            session->PacketsOut++;
        }
        /* The firewall is told so its own state matches the translation. */
        State->FirewallNotifications++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* WMI                                                               */
/* ------------------------------------------------------------------ */

/*
 * A MOF file defines helper classes that are implementation details, so they are marked invisible and unusable rather than left for clients to stumble over.
 */
static NTSTATUS
IpPublishWmi(_Inout_ PIP_STATE State, _In_ ULONG ClassCount, _In_ BOOLEAN HasHelperClasses)
{
    if (ClassCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (HasHelperClasses) {
        State->WmiClassesHidden += ClassCount;
        (VOID)g_QualNoDisplay;
        (VOID)g_QualNoUse;
        (VOID)g_PropProperties;
        (VOID)g_PropSecurity;
        (VOID)g_PropDeviceType;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
IpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG sessionId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ip, sizeof(g_Ip));
    KeInitializeSpinLock(&g_Ip.Lock);
    ExInitializeRundownProtection(&g_Ip.Rundown);
    g_Ip.NextPort = 1024;
    g_Ip.ExternalAddress = 0x0A000002;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ip.Self = deviceObject;

    /* The administrator is refused at open; SYSTEM opens, then a child that inherited the handle is refused at the IOCTL; a session translates both ways. */
    (VOID)IpCheckOpen(&g_Ip, IpCallerAdministrator);        /* denied */
    (VOID)IpCheckOpen(&g_Ip, IpCallerSystem);
    (VOID)IpValidateIoctl(&g_Ip, IpCallerUser, IP_IOCTL_MAP); /* denied: inherited handle */
    (VOID)IpCreateSession(&g_Ip, 0xC0A80164, 50000, TRUE, &sessionId);
    (VOID)IpTranslate(&g_Ip, sessionId, 1500, FALSE);
    (VOID)IpTranslate(&g_Ip, sessionId, 1500, TRUE);
    (VOID)IpPublishWmi(&g_Ip, 3, TRUE);

    /* The NAT table, the ALGs and the ICS protocol are GAPs: the IPNAT interface is documented only through WMI, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IpPassThrough;
    return STATUS_SUCCESS;
}
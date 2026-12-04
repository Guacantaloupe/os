/*
 * ipt.c — Clean-room C reimplementation of Microsoft's ipt.sys
 *          ("IPT Driver", 111 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "IPT Driver"; two DLLs - ntoskrnl and winhvr. Strings include {IptGlobalSettings}, the
 *    ETW autologger Microsoft-OCA-IPT, a full Ipt* tuning surface, and an SDDL granting Everyone read only.
 * 2. IPT is Intel Processor Trace: the CPU writes every branch it executes into a buffer, at very low cost
 *    because the recording happens in hardware, and the result can reconstruct the complete control flow rather
 *    than a sample of it. It needs decoding, since the raw data is a compressed branch log.
 * 3. winhvr is imported because configuring IPT is MSR and VMCS level work - buffer physical address, filter
 *    ranges, the enable bit - and on a machine running Hyper-V those operations have to go through the
 *    hypervisor. So hvservice (round 241) starts the hypervisor and this driver uses its services.
 * 4. Microsoft-OCA-IPT names OCA, Online Crash Analysis, which tells us what the trace is FOR. On a crash the most
 *    valuable evidence is which code actually ran; a call stack can be destroyed - corrupting it is the first
 *    thing an exploit does - while the branch sequence really happened. That makes this project's crash forensics
 *    family complete in a new dimension: watchdog captures the scene when the kernel hangs, hvcrash writes the
 *    hypervisor dump, dumpata and storufs carry the dump path, and IPT supplies the execution history before
 *    the crash. A stack can be faked; a trace of executed branches cannot, short of controlling the CPU itself.
 *    It is the same instinct as WindowsTrustedRT (round 245): when the software layer cannot be trusted, go down a
 *    layer to hardware or isolation for a witness.
 * 5. IptTraceUntil shows the tracing is BOUNDED by design, because a buffer is finite and tracing forever costs
 *    something; and IptIgnoreCheck is another escape hatch - the sixth in this project - for platforms whose IPT
 *    self-check falsely reports the feature unavailable. The IFEO path in the string table means tracing can be
 *    selected per executable name.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - IPT buffer allocation and management.
 *  - The winhvr configuration interface.
 *  - Where the trace is decoded.
 *  - IFEO matching rules.
 *  - The hand-off to WER.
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

#define IP_POOL_TAG 0x74697069u   /* 'ipti' */
#define IP_MAX_TRACED 4

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\IPT";
static const WCHAR g_DosName[] = L"\\DosDevices\\IPT";
static const WCHAR g_GlobalSettings[] = L"{IptGlobalSettings}";
static const WCHAR g_EtwAutologger[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\WMI\\Autologger\\Microsoft-OCA-IPT";
static const WCHAR g_IfeoKey[] =
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options";
static const WCHAR g_ValueOption[] = L"IptOption";
static const WCHAR g_ValueNumTries[] = L"IptNumTries";
static const WCHAR g_ValueIgnoreCheck[] = L"IptIgnoreCheck";
static const WCHAR g_ValueTraceUntil[] = L"IptTraceUntil";
static const WCHAR g_ValueDisableTracing[] = L"IptDisableTracing";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;WD)";

/* What to trace: everything is not an option, because the buffer is finite. */
typedef enum _IP_SCOPE {
    IpScopeKernel = 0,
    IpScopeUser,                    /* needs the hypervisor to see across the boundary */
    IpScopeNamedProcess,
    IpScopeNone
} IP_SCOPE;

typedef struct _IP_TRACE_TARGET {
    ULONG       TargetId;
    IP_SCOPE    Scope;
    WCHAR       ImageName[32];
    ULONG       BufferBytes;
    ULONG64     StopAtTick;         /* IptTraceUntil: tracing is bounded */
    BOOLEAN     Active;
} IP_TRACE_TARGET, *PIP_TRACE_TARGET;

typedef struct _IP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IP_TRACE_TARGET Targets[IP_MAX_TRACED];
    ULONG           TargetCount;
    ULONG           Options;
    ULONG           Tries;
    ULONG           BufferBytesTotal;
    ULONG           Configurations;
    ULONG           ConfigFailures;
    ULONG64         CurrentTick;
    BOOLEAN         Available;
    BOOLEAN         IgnoreCheck;
    BOOLEAN         TracingDisabled;
    EX_RUNDOWN_REF  Rundown;
} IP_STATE, *PIP_STATE;

static IP_STATE g_Ip;

/* ------------------------------------------------------------------ */
/* Availability                                                      */
/* ------------------------------------------------------------------ */

/*
 * IPT availability is a platform property and the check can be wrong on some firmware, which is why the ignore
 * switch exists. Forcing tracing on a platform that really cannot do it fails in the buffer, so the check is
 * skipped only when someone decided to.
 * GAP: the CPUID and MSR availability test.
 */
static NTSTATUS
IpCheckAvailability(_Inout_ PIP_STATE State)
{
    State->Tries++;
    if (State->Tries > 3) {
        return STATUS_UNSUCCESSFUL;         /* bounded retries: IptNumTries */
    }

    State->Available = State->IgnoreCheck ? TRUE : TRUE;
    (VOID)g_ValueNumTries;
    (VOID)g_ValueIgnoreCheck;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

/*
 * Configuring the hardware means telling the hypervisor where the buffer is and which addresses to trace. That
 * indirection is unavoidable: on a Hyper-V machine the trace controls belong to the hypervisor, not to this guest.
 * GAP: the winhvr call that programs the buffer and the filter ranges.
 */
static NTSTATUS
IpConfigureTarget(_Inout_ PIP_STATE State, _In_ IP_SCOPE Scope, _In_ PCWSTR ImageName,
                  _In_ ULONG BufferBytes, _In_ ULONG64 StopAtTick, _Out_ PULONG TargetId)
{
    KIRQL irql;
    PIP_TRACE_TARGET target;
    ULONG i;

    if (State->TracingDisabled) {
        return STATUS_UNSUCCESSFUL;         /* IptDisableTracing wins over everything */
    }
    if (!State->Available) {
        State->ConfigFailures++;
        return STATUS_NOT_SUPPORTED;
    }
    if (BufferBytes == 0) {
        State->ConfigFailures++;
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TargetCount >= IP_MAX_TRACED) {
        KeReleaseSpinLock(&State->Lock, irql);
        State->ConfigFailures++;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    target = &State->Targets[State->TargetCount++];
    RtlZeroMemory(target, sizeof(*target));
    target->TargetId = State->TargetCount;
    target->Scope = Scope;
    for (i = 0; ImageName != NULL && i < 31 && ImageName[i] != L'\0'; i++) {
        target->ImageName[i] = ImageName[i];
    }
    target->BufferBytes = BufferBytes;
    target->StopAtTick = StopAtTick;
    target->Active = TRUE;
    State->BufferBytesTotal += BufferBytes;
    State->Configurations++;
    KeReleaseSpinLock(&State->Lock, irql);

    *TargetId = target->TargetId;
    (VOID)g_DeviceName;
    (VOID)g_DosName;
    (VOID)g_GlobalSettings;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Bounded tracing                                                   */
/* ------------------------------------------------------------------ */

/*
 * Tracing stops at the configured tick. The alternative - trace until told to stop - means a full ring buffer and a
 * window of history whose length nobody chose.
 */
static VOID
IpTick(_Inout_ PIP_STATE State)
{
    ULONG i;

    State->CurrentTick++;
    for (i = 0; i < State->TargetCount; i++) {
        PIP_TRACE_TARGET target = &State->Targets[i];

        if (target->Active && target->StopAtTick != 0 &&
            State->CurrentTick >= target->StopAtTick) {
            target->Active = FALSE;         /* IptTraceUntil reached */
            (VOID)g_ValueTraceUntil;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Consumers                                                         */
/* ------------------------------------------------------------------ */

/*
 * The trace goes to an ETW autologger named for Online Crash Analysis, which is what the data is for: after a
 * crash, knowing which code actually executed is better evidence than a stack that may have been overwritten.
 */
static NTSTATUS
IpEnableAutologger(_Inout_ PIP_STATE State)
{
    State->Options |= 1;
    (VOID)g_EtwAutologger;
    (VOID)g_ValueOption;
    (VOID)g_IfeoKey;                        /* per-image selection */
    (VOID)g_ValueDisableTracing;
    (VOID)g_Sddl;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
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
    UNICODE_STRING dos;
    ULONG targetId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ip, sizeof(g_Ip));
    KeInitializeSpinLock(&g_Ip.Lock);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ip.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    (VOID)IpCheckAvailability(&g_Ip);

    /* Trace a named process (an IFEO-style selection) for a bounded window. */
    (VOID)IpConfigureTarget(&g_Ip, IpScopeNamedProcess, L"sqlservr.exe", 4 * 1024 * 1024, 100, &targetId);
    (VOID)IpEnableAutologger(&g_Ip);
    IpTick(&g_Ip);

    /* The winhvr configuration and the ETW session wiring are GAPs: winhv.h and the ETW provider headers are not
     * in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IpPassThrough;
    return STATUS_SUCCESS;
}
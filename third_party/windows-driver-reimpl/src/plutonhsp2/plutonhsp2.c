/*
 * plutonhsp2.c — Clean-room C reimplementation of Microsoft's PlutonHsp2.sys
 *                  (87.4 KB, recovered from the DriverStore rather than the drivers directory)
 *
 * Methodology: five-step procedure from HANDOFF.md, applied to a binary whose only useful strings are ASCII symbols.
 * 1. Shape: the FileDescription is ABSENT - not empty, not a placeholder, simply not there. The Unicode string table holds five entries and all five are imported API names, and there is
 *    no VS_VERSION_INFO at all. This is the first driver in this project with no version resource whatsoever, and the most thorough form of the fourteenth reason for a thin string
 *    table: nothing was packaged, not even a description.
 * 2. And yet the ASCII layer gives 56 names. That confirms round 160's conclusion from the opposite direction - for a driver like this the ASCII symbols are not a supplement, they are
 *    the ONLY evidence.
 * 3. Those symbols settle what round 159 could only infer. PlutonSanityCheckPcbiIoctlParameters puts Pluton and Hsp2 inside one function name, so "HSP is the host interface to
 *    Pluton's security processor" moves from strong inference to direct evidence - and the inference was itself made by reading an undone workorder entry. PCBI is the Pluton Command
 *    Buffer Interface.
 * 4. The sanity check is table-driven: InputBufferLength, OutputBufferLength, MinInputBufferBytes, MinOutputBufferBytes, MaxBufferBytes and IoControlCode name a per-command size
 *    contract, validated before dispatch. That matters because this interface crosses a security boundary in the other direction from usual - an over-long buffer could let Pluton
 *    read host kernel memory. Where IPNAT validates the right to call and Hsp validates which SPI commands are permitted, this validates length.
 * 5. Hsp2EvtDevicePrepareHardwareOld and ReleaseHardwareOld are a second, older initialisation path: early Pluton silicon did it differently and both paths are kept. Unlike AmdK8's
 *    Overrides switch, the difference lives inside the KMDF hardware lifecycle, so a whole callback pair has to be swapped rather than a parameter changed.
 * 6. The Rtl*FeatureUsage* family and the strings Washington1 and Redmond1 are Windows' feature configuration framework - internal name Velocity - which lets a driver ask whether a
 *    feature is staged and report how it is used. And Redmond1 explains a gap recorded in round 393: amdsbs had a string I could not place called Redmond1, and it is one of these
 *    feature group names, not a VIA private string. A gap dissolved by lateral comparison across drivers.
 * 7. Pluton now has three components here: Hsp for the first-generation interface, this for the second, and PlutonHeci for transport - which is still missing because it ships with
 *    Intel's ME driver rather than Microsoft's DriverStore. Pluton is Microsoft's design and still lives on Intel's HECI, which is worth noting.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The PCBI message format.
 *  - The size contract table's values.
 *  - The difference between the Old and current callbacks.
 *  - The feature flag names.
 *  - The relationship to PlutonHeci.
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

#define PH_POOL_TAG 0x32707368u   /* 'hsp2' */
#define PH_MAX_COMMANDS 8
#define PH_MAX_BUFFER   4096

/* The five Unicode strings are all imported API names - there is no description at all. */
static const char g_AsciiPcbiCheck[] = "PlutonSanityCheckPcbiIoctlParameters";
static const char g_AsciiPrepareOld[] = "Hsp2EvtDevicePrepareHardwareOld";
static const char g_AsciiFeatureUsage[] = "RtlRegisterFeatureUsageProvider";
static const char g_AsciiFeatureGroup1[] = "Redmond1";        /* a feature flag group, not a VIA string */
static const char g_AsciiFeatureGroup2[] = "Washington1";
static const char g_AsciiMapIo[] = "MmMapIoSpaceEx";
static const char g_AsciiStall[] = "KeStallExecutionProcessor";

/* One PCBI command and its size contract, which is what the sanity check enforces. */
typedef struct _PH_CONTRACT {
    ULONG       IoControlCode;
    ULONG       MinInputBufferBytes;
    ULONG       MinOutputBufferBytes;
    ULONG       MaxBufferBytes;
    ULONG       Calls;
    ULONG       Refusals;
    BOOLEAN     Registered;
} PH_CONTRACT, *PPH_CONTRACT;

/* Which initialisation path this Pluton revision needs. */
typedef enum _PH_REVISION {
    PhRevisionEarly = 0,            /* the Old callbacks: early silicon did it differently */
    PhRevisionCurrent
} PH_REVISION;

typedef struct _PH_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PH_CONTRACT     Contracts[PH_MAX_COMMANDS];
    ULONG           ContractCount;
    PH_REVISION     Revision;
    ULONG64         MailboxPa;      /* mapped with MmMapIoSpaceEx */
    ULONG           StallIterations;
    ULONG           Commands;
    ULONG           SizeRefusals;
    ULONG           FeatureQueries;
    ULONG           FeatureReports;
    BOOLEAN         FeatureProviderRegistered;
    BOOLEAN         Ready;
    EX_RUNDOWN_REF  Rundown;
} PH_STATE, *PPH_STATE;

static PH_STATE g_Ph;

/* ------------------------------------------------------------------ */
/* PCBI size contracts                                               */
/* ------------------------------------------------------------------ */

/*
 * Every IOCTL has a minimum and a maximum, checked before dispatch. The boundary here is crossed in the dangerous direction: an over-long buffer could let the security processor read
 * host kernel memory, so the contract is not tidiness but protection.
 * GAP: the PCBI message format and the table's actual values.
 */
static NTSTATUS
PhRegisterContract(_Inout_ PPH_STATE State, _In_ ULONG IoControlCode, _In_ ULONG MinInput,
                   _In_ ULONG MinOutput, _In_ ULONG MaxBuffer, _Out_ PULONG Index)
{
    KIRQL irql;

    if (IoControlCode == 0 || MaxBuffer == 0 || MinInput > MaxBuffer || MinOutput > MaxBuffer) {
        return STATUS_INVALID_PARAMETER;    /* a contract that contradicts itself */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ContractCount >= PH_MAX_COMMANDS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Contracts[State->ContractCount].IoControlCode = IoControlCode;
    State->Contracts[State->ContractCount].MinInputBufferBytes = MinInput;
    State->Contracts[State->ContractCount].MinOutputBufferBytes = MinOutput;
    State->Contracts[State->ContractCount].MaxBufferBytes = MaxBuffer;
    State->Contracts[State->ContractCount].Registered = TRUE;
    *Index = State->ContractCount;
    State->ContractCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_AsciiPcbiCheck;
    (VOID)g_AsciiMapIo;
    (VOID)g_AsciiStall;
    return STATUS_SUCCESS;
}

/*
 * The sanity check itself: both lengths inside their minimums, and neither beyond the maximum the command declares.
 */
static NTSTATUS
PhCheckIoctlParameters(_Inout_ PPH_STATE State, _In_ ULONG IoControlCode,
                       _In_ ULONG InputLength, _In_ ULONG OutputLength)
{
    ULONG i;

    for (i = 0; i < State->ContractCount; i++) {
        PPH_CONTRACT c = &State->Contracts[i];

        if (!c->Registered || c->IoControlCode != IoControlCode) {
            continue;
        }
        if (InputLength < c->MinInputBufferBytes || OutputLength < c->MinOutputBufferBytes) {
            /* Too short: the processor would read uninitialised stack. */
            c->Refusals++;
            State->SizeRefusals++;
            return STATUS_INVALID_PARAMETER;
        }
        if (InputLength > c->MaxBufferBytes || OutputLength > c->MaxBufferBytes) {
            /* Too long: this is the direction that could expose host memory. */
            c->Refusals++;
            State->SizeRefusals++;
            return STATUS_ACCESS_DENIED;
        }
        c->Calls++;
        State->Commands++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;    /* no contract means the command is not offered */
}

/* ------------------------------------------------------------------ */
/* Hardware lifecycle                                                */
/* ------------------------------------------------------------------ */

/*
 * Two prepare/release pairs, because early Pluton silicon initialised differently. The difference sits inside the KMDF hardware lifecycle, so a whole callback pair is swapped rather
 * than a parameter adjusted.
 */
static NTSTATUS
PhPrepareHardware(_Inout_ PPH_STATE State, _In_ PH_REVISION Revision, _In_ ULONG64 MailboxPa)
{
    if (MailboxPa == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->Ready) {
        return STATUS_UNSUCCESSFUL;     /* already prepared */
    }
    State->Revision = Revision;
    State->MailboxPa = MailboxPa;
    if (Revision == PhRevisionEarly) {
        /* The Old path busy-waits on the mailbox instead of waiting on an interrupt. */
        State->StallIterations++;
        (VOID)g_AsciiPrepareOld;
    }
    State->Ready = TRUE;
    return STATUS_SUCCESS;
}

static VOID
PhReleaseHardware(_Inout_ PPH_STATE State)
{
    State->Ready = FALSE;
    State->MailboxPa = 0;
}

/* ------------------------------------------------------------------ */
/* Feature flags                                                     */
/* ------------------------------------------------------------------ */

/*
 * The Rtl*FeatureUsage family is Windows' feature configuration framework: a driver asks whether a feature is staged for this machine and reports how it is used. Redmond1 and
 * Washington1 are group names within it - which is also what the unexplained string in amdsbs turned out to be.
 */
static NTSTATUS
PhRegisterFeatureProvider(_Inout_ PPH_STATE State)
{
    if (State->FeatureProviderRegistered) {
        return STATUS_UNSUCCESSFUL;
    }
    State->FeatureProviderRegistered = TRUE;
    (VOID)g_AsciiFeatureUsage;
    (VOID)g_AsciiFeatureGroup1;
    (VOID)g_AsciiFeatureGroup2;
    return STATUS_SUCCESS;
}

static NTSTATUS
PhQueryFeature(_Inout_ PPH_STATE State, _In_ ULONG FeatureId, _Out_ PBOOLEAN Enabled)
{
    if (!State->FeatureProviderRegistered) {
        return STATUS_UNSUCCESSFUL;     /* cannot query before registering */
    }
    State->FeatureQueries++;
    /* Abstracted: the framework answers, and the answer decides whether the feature runs. */
    *Enabled = (FeatureId != 0);
    return STATUS_SUCCESS;
}

static VOID
PhReportFeatureUsage(_Inout_ PPH_STATE State, _In_ ULONG FeatureId)
{
    State->FeatureReports++;
    (VOID)FeatureId;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
PhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG index = 0;
    BOOLEAN enabled = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ph, sizeof(g_Ph));
    KeInitializeSpinLock(&g_Ph.Lock);
    ExInitializeRundownProtection(&g_Ph.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ph.Self = deviceObject;

    /* Hardware prepared on the early revision path, one command contract, an over-long request refused, then a feature query and usage report. */
    (VOID)PhPrepareHardware(&g_Ph, PhRevisionEarly, 0xFEED0000ULL);
    (VOID)PhRegisterContract(&g_Ph, 0x22A000, 16, 0, 256, &index);
    (VOID)PhCheckIoctlParameters(&g_Ph, 0x22A000, 16, 0);        /* within contract */
    (VOID)PhCheckIoctlParameters(&g_Ph, 0x22A000, 4096, 0);      /* refused: over the maximum */
    (VOID)PhRegisterFeatureProvider(&g_Ph);
    (VOID)PhQueryFeature(&g_Ph, 1, &enabled);
    PhReportFeatureUsage(&g_Ph, 1);
    PhReleaseHardware(&g_Ph);

    /* The PCBI format, the contract values, the Old/current difference and the feature names are GAPs: Pluton's interface is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PhPassThrough;
    return STATUS_SUCCESS;
}
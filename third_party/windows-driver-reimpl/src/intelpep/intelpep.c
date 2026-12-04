/*
 * intelpep.c — Clean-room C reimplementation of Microsoft's intelpep.sys
 *              ("Intel Power Engine Plugin", 642 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Intel Power Engine Plugin"; three DLLs - ntoskrnl, HAL and WDFLDR. Strings include S0ix blocker and halt registers, Package C-state counters and DTS.
 * 2. A PEP is a power engine plugin: pdc, already done, decides which power policy Windows wants, and a PEP knows how to achieve it on a particular SoC. So the split is policy
 *    versus capability, and this driver is the only place where Intel's own semantics for its PMC registers enter the system.
 * 3. S0ix is Modern Standby. Traditional S3 powers the CPU down and takes seconds to wake; S0ix keeps the machine nominally in S0 at minimum power, with cores halted, most
 *    devices off but networking and audio alive - which is why a closed laptop still receives mail. S0ixBlockerEnablePolicyRegister exists because devices may veto the
 *    transition, a device asserting a constraint on the system's power state.
 * 4. Package C-states go deeper than core C-states: C6 halts a core keeping its state, while Package C10 cuts power to the whole package. ErC10AccountingRegister records time
 *    spent there, and that accounting matters because the OS must know whether its policy worked - a CPU that rarely reaches C10 has something preventing it. Decision,
 *    execution, accounting and feedback form a loop, and this driver supplies the accounting.
 * 5. EnableDTS is a policy too: digital thermal sensors can be switched off to save power where precision is not needed, while a laptop needs them for fan control and thermal
 *    protection. Parking is core parking - taking idle cores out of scheduling - which alongside intelppm's P-states gives Windows both frequency and core-count control.
 * 6. The two "duplicate match not allowed" errors show that this driver keeps a device match table and refuses a second rule matching the same device. Two PEP rules on one device
 *    would produce undefined behaviour, so failing loudly is right - the same determinism argument as FltMgr's altitude conflicts.
 * 7. Power management here is a distributed system with five roles: pdc decides, CEA aggregates, and intelpep, intelppm and the device drivers execute at three different levels.
 *    No component knows the whole picture, and they work together - which is why intelpep is 642 KB, since it coordinates the transition of every power domain in the SoC.
 * 8. That size is also the architectural price of Modern Standby: S3 needs almost nothing from drivers because the machine is off, while S0ix needs every driver to handle "low
 *    power but still alive". Hardware capability decides software complexity, as with spaceport's cross-disk coordination and stornvme's per-CPU queues.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The PMC mailbox protocol.
 *  - S0ix entry and exit.
 *  - C-state transition timing.
 *  - The device match table format.
 *  - The pdc interface.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define IP_POOL_TAG 0x70657069u   /* 'ipep' */
#define IP_MAX_DEVICES 8
#define IP_MAX_DOMAINS 4

/* Observed strings: S0ix, Package C-state and thermal. */
static const WCHAR g_ValueCtaInterface[] = L"EnableCtaInterface";
static const WCHAR g_ValueEnableDts[] = L"EnableDTS";
static const WCHAR g_ValueParking[] = L"Parking";
static const WCHAR g_S0ixBlocker[] = L"S0ixBlockerEnablePolicyRegister";
static const WCHAR g_SlpS0Halt[] = L"ErSlpS0HaltRegister";
static const WCHAR g_C10Accounting[] = L"ErC10AccountingRegister";
static const WCHAR g_StartPkgcCounter[] = L"StartPkgcFlowCounterCommand";
static const WCHAR g_ErrDupDevice[] = L"Duplicate device match not allowed";
static const WCHAR g_ErrDupPcie[] = L"Duplicate PCIe device match not allowed";
static const WCHAR g_DsmFunction[] = L"DSM Function invoked";
static const WCHAR g_AcpiDebug[] = L"ACPI\\DEBUG";
static const WCHAR g_RpNonPoFx[] = L"RpNonPoFxPdoStorportNotFound";

/* The power domains an Intel SoC exposes to the plugin. */
typedef enum _IP_DOMAIN {
    IpDomainCpu = 0,
    IpDomainGfx,
    IpDomainSa,                     /* system agent */
    IpDomainIo
} IP_DOMAIN;

typedef struct _IP_DEVICE {
    ULONG       DeviceId;
    IP_DOMAIN   Domain;
    BOOLEAN     BlocksS0ix;         /* a device may veto the transition */
    BOOLEAN     Matched;
} IP_DEVICE, *PIP_DEVICE;

typedef struct _IP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IP_DEVICE       Devices[IP_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG64         C10Ticks;       /* the accounting that closes the loop */
    ULONG           S0ixEntries;
    ULONG           S0ixRefusals;   /* blocked by a device */
    ULONG           DuplicateRefusals;
    ULONG           DsmCalls;
    ULONG           ParkingChanges;
    BOOLEAN         DtsEnabled;
    BOOLEAN         ParkingEnabled;
    EX_RUNDOWN_REF  Rundown;
} IP_STATE, *PIP_STATE;

static IP_STATE g_Ip;

/* ------------------------------------------------------------------ */
/* Device matching                                                   */
/* ------------------------------------------------------------------ */

/*
 * Two PEP rules matching one device would make behaviour undefined, so a duplicate is refused rather than resolved arbitrarily - the same determinism argument as filter altitude
 * conflicts.
 */
static NTSTATUS
IpMatchDevice(_Inout_ PIP_STATE State, _In_ ULONG HardwareId, _In_ IP_DOMAIN Domain,
              _In_ BOOLEAN IsPcie, _Out_ PULONG DeviceId)
{
    KIRQL irql;
    PIP_DEVICE device;

    KeAcquireSpinLock(&State->Lock, &irql);

    for (ULONG i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceId == HardwareId) {
            /* Already claimed by a rule: refuse the second one. */
            State->DuplicateRefusals++;
            KeReleaseSpinLock(&State->Lock, irql);
            (VOID)(IsPcie ? g_ErrDupPcie : g_ErrDupDevice);
            return STATUS_UNSUCCESSFUL;
        }
    }
    if (State->DeviceCount >= IP_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceId = HardwareId;
    device->Domain = Domain;
    device->Matched = TRUE;
    *DeviceId = device->DeviceId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* S0ix                                                              */
/* ------------------------------------------------------------------ */

/*
 * A device asserting a blocker prevents the system entering Modern Standby - which is why a single badly behaved driver can drain a laptop's battery overnight instead of
 * sleeping. The refusal is counted so the cause can be found.
 */
static NTSTATUS
IpEnterS0ix(_Inout_ PIP_STATE State)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].BlocksS0ix) {
            /* Vetoed: some device is not ready to lose power. */
            State->S0ixRefusals++;
            (VOID)g_S0ixBlocker;
            return STATUS_DEVICE_BUSY;
        }
    }
    State->S0ixEntries++;
    (VOID)g_SlpS0Halt;
    return STATUS_SUCCESS;
}

static VOID
IpSetS0ixBlocker(_Inout_ PIP_STATE State, _In_ ULONG DeviceId, _In_ BOOLEAN Blocks)
{
    for (ULONG i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceId == DeviceId) {
            State->Devices[i].BlocksS0ix = Blocks;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Package C-states                                                  */
/* ------------------------------------------------------------------ */

/*
 * Accounting is what closes the loop: the policy decides, the hardware executes, and these counters say whether it worked. A CPU that never reaches C10 has something keeping it
 * awake, and without the numbers nobody could tell.
 */
static VOID
IpAccountC10(_Inout_ PIP_STATE State, _In_ ULONG64 Ticks)
{
    State->C10Ticks += Ticks;
    (VOID)g_C10Accounting;
    (VOID)g_StartPkgcCounter;
}

/*
 * Thermal sensors can be off where precision is not needed; a laptop cannot do that because fan control depends on them.
 */
static VOID
IpConfigureThermal(_Inout_ PIP_STATE State, _In_ BOOLEAN Enabled)
{
    State->DtsEnabled = Enabled;
    (VOID)g_ValueEnableDts;
    (VOID)g_ValueCtaInterface;
}

/*
 * Core parking takes idle cores out of scheduling, and together with intelppm's P-states gives Windows control of both frequency and core count.
 */
static VOID
IpSetParking(_Inout_ PIP_STATE State, _In_ BOOLEAN Enabled)
{
    if (State->ParkingEnabled != Enabled) {
        State->ParkingChanges++;
    }
    State->ParkingEnabled = Enabled;
    (VOID)g_ValueParking;
}

/* ------------------------------------------------------------------ */
/* ACPI                                                              */
/* ------------------------------------------------------------------ */

/*
 * The _DSM method is how ACPI passes platform-specific functions, which is where Intel's own power knobs reach the plugin.
 */
static NTSTATUS
IpInvokeDsm(_Inout_ PIP_STATE State)
{
    State->DsmCalls++;
    (VOID)g_DsmFunction;
    (VOID)g_AcpiDebug;
    (VOID)g_RpNonPoFx;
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
    ULONG deviceId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ip, sizeof(g_Ip));
    KeInitializeSpinLock(&g_Ip.Lock);
    ExInitializeRundownProtection(&g_Ip.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ip.Self = deviceObject;

    /* Two devices matched, one of them blocking S0ix so the first attempt is refused, then accounting and thermal and parking are configured. */
    (VOID)IpMatchDevice(&g_Ip, 0x1000, IpDomainCpu, FALSE, &deviceId);
    (VOID)IpMatchDevice(&g_Ip, 0x2000, IpDomainIo, TRUE, &deviceId);
    (VOID)IpMatchDevice(&g_Ip, 0x1000, IpDomainGfx, FALSE, &deviceId);   /* duplicate refused */
    IpSetS0ixBlocker(&g_Ip, 0x2000, TRUE);
    (VOID)IpEnterS0ix(&g_Ip);          /* refused: a device vetoed */
    IpSetS0ixBlocker(&g_Ip, 0x2000, FALSE);
    (VOID)IpEnterS0ix(&g_Ip);          /* accepted */
    IpAccountC10(&g_Ip, 100000);
    IpConfigureThermal(&g_Ip, TRUE);
    IpSetParking(&g_Ip, TRUE);
    (VOID)IpInvokeDsm(&g_Ip);

    /* The PMC mailbox, the S0ix sequences and the device match table format are GAPs: the Intel PMC interface is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IpPassThrough;
    return STATUS_SUCCESS;
}
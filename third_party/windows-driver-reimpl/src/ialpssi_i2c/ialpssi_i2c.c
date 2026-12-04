/*
 * ialpssi_i2c.c — Clean-room C reimplementation of Intel's iaLPSSi_I2C.sys
 *                  ("Intel(R) Serial IO I2C Controller Driver", 110 KB, 1.1.253.0)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription belongs to the same family as iai2c (round 229): "Intel(R) Serial IO I2C". But the
 *    naming and the version line differ - iaLPSSi with 1.1.x here, iai2c on 30.x - because Intel shipped two
 *    generations: LPSS (Low Power SubSystem) for Bay Trail and Braswell, then LPSS2 / iai2c from Skylake onward. With
 *    this file the project covers both generations of Intel Serial IO, I2C and GPIO.
 * 2. The SDDL introduces two principals not seen before in this project:
 *        D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GRGW;;;LS)(A;;GRGW;;;RC)
 *    LS is Local Service and RC is Restricted Code. Their presence is the sensor hub: the sensor service runs as Local
 *    Service and has to read the sensors on this bus, while RC covers a sandboxed built-in component. Note GRGW rather
 *    than read only, because an I2C client must WRITE configuration commands, not merely read data. That is a further
 *    step in this project's ACL evolution, from Everyone, IU and UD to actual service accounts.
 * 3. MonitorOnIdleTimeout makes the same trade HidSpiCx made with MaxPowerOnTime: an idle I2C controller still burns
 *    power keeping its clock and watching the bus, so it is shut down after a period of inactivity and woken on the next
 *    access. Latency against energy, on a device where both are visible to the user.
 * 4. "Failed to create delay timer" is a user-visible failure, and its existence is evidence that this driver honours
 *    microsecond timing with a timer rather than a stall - the same requirement iai2c meets with
 *    KeStallExecutionProcessor. I2C needs settling and release times, and without a timer it cannot guarantee them.
 * 5. The two generations are worth comparing precisely because they are not copy-and-paste: same problem, different
 *    timing mechanism, different power policy, a wider ACL. That is what platform-driven evolution looks like, as
 *    opposed to the pure variant files noted in round 235.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - How much code the two generations share.
 *  - The timing parameters.
 *  - The idle timeout value.
 *  - Who consumes the LS and RC grants.
 *  - The relationship to spbcx.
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
NTKERNELAPI VOID NTAPI KeStallExecutionProcessor(_In_ ULONG MicroSeconds);

#define II_POOL_TAG 0x31696961u   /* 'aii1' */
#define II_MAX_TRANSFERS 32

/* Observed strings. */
static const WCHAR g_ValueMonitorIdleTimeout[] = L"MonitorOnIdleTimeout";
static const WCHAR g_DisabledState[] = L"Disabled";
static const WCHAR g_ErrorNoTimer[] = L"Failed to create delay timer";
static const WCHAR g_Sddl[] =
    L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GRGW;;;LS)(A;;GRGW;;;RC)";

/* The principals that matter, including the two service accounts this generation added. */
typedef enum _II_PRINCIPAL {
    IiSystem = 0,
    IiAdministrators,
    IiEveryone,
    IiLocalService,                 /* the sensor service */
    IiRestrictedCode                /* a sandboxed component */
} II_PRINCIPAL;

/* Where the delay comes from. The first generation used a timer; the second stalls the processor. */
typedef enum _II_TIMING {
    IiTimingDelayTimer = 0,
    IiTimingProcessorStall
} II_TIMING;

/* One transfer on the bus. */
typedef struct _II_TRANSFER {
    UCHAR   SlaveAddress;
    UCHAR   Data[II_MAX_TRANSFERS];
    ULONG   Length;
    BOOLEAN IsRead;
    BOOLEAN Completed;
} II_TRANSFER, *PII_TRANSFER;

typedef struct _II_CONTROLLER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    II_TIMING       Timing;
    ULONG           ClockHz;
    ULONG           IdleTimeoutMs;
    ULONG64         IdleMs;
    ULONG           Transfers;
    ULONG           WakeCounts;
    ULONG           TimerCreateFailures;
    BOOLEAN         MonitorEnabled;
    BOOLEAN         BusBusy;
    EX_RUNDOWN_REF  Rundown;
} II_CONTROLLER, *PII_CONTROLLER;

static II_CONTROLLER g_Ii;

/* ------------------------------------------------------------------ */
/* Access                                                            */
/* ------------------------------------------------------------------ */

/*
 * Everyone, Local Service and Restricted Code all get read AND write, because an I2C client writes configuration to the
 * device as well as reading from it. The sensor service in particular cannot work with a read-only grant.
 */
static BOOLEAN
IiMayAccess(_In_ II_PRINCIPAL Principal)
{
    return (Principal != (II_PRINCIPAL)-1) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* Timing                                                            */
/* ------------------------------------------------------------------ */

/*
 * Without the delay timer the driver cannot guarantee settling and release times, so it reports the failure rather than
 * running the bus outside spec and hoping. The fallback is a processor stall, which is what the second generation uses
 * as its only mechanism.
 * GAP: the timer object and the coupling to the transfer state machine.
 */
static NTSTATUS
IiInitTiming(_Inout_ PII_CONTROLLER State, _In_ BOOLEAN TimerAvailable)
{
    if (TimerAvailable) {
        State->Timing = IiTimingDelayTimer;
        (VOID)g_ErrorNoTimer;
        return STATUS_SUCCESS;
    }

    /* A user-visible failure, then a degraded but workable fallback. */
    State->TimerCreateFailures++;
    State->Timing = IiTimingProcessorStall;
    return STATUS_UNSUCCESSFUL;
}

static VOID
IiDelay(_Inout_ PII_CONTROLLER State, _In_ ULONG MicroSeconds)
{
    if (State->Timing == IiTimingDelayTimer) {
        /* GAP: KeSetTimer with the interval. */
        return;
    }
    KeStallExecutionProcessor(MicroSeconds);
}

/* ------------------------------------------------------------------ */
/* Transfers                                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS
IiTransfer(_Inout_ PII_CONTROLLER State, _Inout_ PII_TRANSFER Transfer, _In_ II_PRINCIPAL Principal)
{
    if (Transfer == NULL || Transfer->Length == 0 || Transfer->Length > II_MAX_TRANSFERS) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!IiMayAccess(Principal)) {
        return STATUS_UNSUCCESSFUL;
    }
    if (State->BusBusy) {
        return STATUS_UNSUCCESSFUL;         /* one master at a time */
    }
    if (Transfer->SlaveAddress > 0x7F) {
        return STATUS_INVALID_PARAMETER;    /* a 7-bit address cannot exceed 0x7F */
    }

    State->BusBusy = TRUE;

    if (Transfer->IsRead) {
        RtlZeroMemory(Transfer->Data, Transfer->Length);
    }
    /* The bus needs its settling time after the stop condition. */
    IiDelay(State, 1);

    Transfer->Completed = TRUE;
    State->Transfers++;
    State->BusBusy = FALSE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Idle                                                              */
/* ------------------------------------------------------------------ */

/*
 * The same latency-versus-energy trade as the newer HID-over-SPI extension: an idle controller costs power, so it is
 * shut down and woken on demand, and the timeout decides how often that happens.
 */
static VOID
IiTick(_Inout_ PII_CONTROLLER State, _In_ ULONG ElapsedMs)
{
    if (!State->MonitorEnabled) {
        return;
    }
    if (State->BusBusy) {
        State->IdleMs = 0;                  /* activity resets the clock */
        return;
    }
    State->IdleMs += ElapsedMs;
    if (State->IdleTimeoutMs != 0 && State->IdleMs >= State->IdleTimeoutMs) {
        /* GAP: gate the controller's clock. */
        State->IdleMs = 0;
    }
}

static VOID
IiOnAccess(_Inout_ PII_CONTROLLER State, _In_ BOOLEAN WasDisabled)
{
    if (WasDisabled) {
        State->WakeCounts++;
    }
    State->IdleMs = 0;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
IiPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    II_TRANSFER transfer;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ii, sizeof(g_Ii));
    KeInitializeSpinLock(&g_Ii.Lock);
    ExInitializeRundownProtection(&g_Ii.Rundown);
    g_Ii.ClockHz = 400000;
    g_Ii.IdleTimeoutMs = 2000;
    g_Ii.MonitorEnabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ii.Self = deviceObject;

    /* The timer is available here, so the first-generation timing path is taken. */
    (VOID)IiInitTiming(&g_Ii, TRUE);

    RtlZeroMemory(&transfer, sizeof(transfer));
    transfer.SlaveAddress = 0x10;
    transfer.Length = 8;
    transfer.IsRead = TRUE;
    (VOID)IiTransfer(&g_Ii, &transfer, IiLocalService);   /* the sensor service reading */
    IiTick(&g_Ii, 2500);                                  /* long enough to idle down */
    IiOnAccess(&g_Ii, TRUE);

    (VOID)g_ValueMonitorIdleTimeout;
    (VOID)g_DisabledState;
    (VOID)g_Sddl;
    /* The KMDF registration and the SPB interface are GAPs: wdf.h and spbcx.h are not in this header set, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IiPassThrough;
    return STATUS_SUCCESS;
}
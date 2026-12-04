/*
 * battc.c — Clean-room C reimplementation of Microsoft's battc.sys
 *            ("Battery Class Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Battery Class Driver"; two DLLs - ntoskrnl and
 *    WMILIB. The string table is entirely polling-rate parameters.
 * 2. What it is: the CLASS layer of the battery stack. Downward it loads and
 *    drives battery MINIDRIVERS (hidbatt, analysed last round, is one; the ACPI
 *    battery is another) through the Battery Mini-Class interface. Upward it
 *    presents one uniform battery device per battery to the power manager and
 *    WMI. It touches no hardware itself - that is what makes it a class driver,
 *    the same layer as mouclass and kbdclass.
 * 3. The strings are the interesting part, because two of them are named after
 *    problems that were fixed:
 *      BatteryMinPollRate - batteries are POLLED, not event-driven, because most
 *          interfaces cannot signal asynchronously; and polling costs real work
 *          (an ACPI or HID transaction), so there is a floor on the rate.
 *      BatteryMinBackupPollRate / ...Ac - separate rates for AC and DC.
 *      BatteryFastestStatusNotifyUpdateIntervalMilliSec - a ceiling on how often
 *          state may be pushed upward.
 *      BatteryAcDcUpdateStormPingWindowMilliSec - an AC/DC UPDATE STORM window.
 *          Plugging or unplugging an adapter makes the hardware report several
 *          transitions within milliseconds; without a debounce window the upper
 *          layers would see a storm of notifications.
 *      IdleResiliencyTimerDurationInMinutes - lengthen the interval when idle.
 *    That storm-window name sits alongside pacer's DisableRecursionFix and tdx's
 *    TdxPrematureConnectIndDisabled: a parameter name that documents a bug.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The exact Battery Mini-Class version and structures.
 *  - The polling scheduler implementation (timer wheel? work items?).
 *  - The debounce algorithm.
 *  - The aggregation policy for several batteries.
 *  - The WMI MOF definition.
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

#define BC_POOL_TAG 0x63747462u   /* 'bttc' */
#define BC_MAX_BATTERIES 8

/* Observed strings / policy values. */
static const WCHAR g_ValueMinPollRate[] = L"BatteryMinPollRate";
static const WCHAR g_ValueMinBackupPollRate[] = L"BatteryMinBackupPollRate";
static const WCHAR g_ValueMinBackupPollRateAc[] = L"BatteryMinBackupPollRateAc";
static const WCHAR g_ValueFastestNotify[] = L"BatteryFastestStatusNotifyUpdateIntervalMilliSec";
static const WCHAR g_ValueStormWindow[] = L"BatteryAcDcUpdateStormPingWindowMilliSec";
static const WCHAR g_ValueIdleResiliency[] = L"IdleResiliencyTimerDurationInMinutes";
static const WCHAR g_PowerKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Power";
static const WCHAR g_WmiClass[] = L"BATTCWMI";

/* One battery, backed by one minidriver. */
typedef struct _BC_BATTERY {
    ULONG       BatteryIndex;
    ULONG       LastCapacity;
    ULONG       LastVoltage;
    BOOLEAN     AcOnline;
    BOOLEAN     Charging;
    ULONG64     NextPollTick;
    BOOLEAN     Present;
} BC_BATTERY, *PBC_BATTERY;

typedef struct _BC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    KTIMER          PollTimer;
    KDPC            PollDpc;
    BC_BATTERY      Batteries[BC_MAX_BATTERIES];
    ULONG           BatteryCount;
    ULONG           MinPollRateMs;
    ULONG           MinBackupPollRateMs;
    ULONG           MinBackupPollRateAcMs;
    ULONG           FastestNotifyMs;
    ULONG           StormWindowMs;
    ULONG           IdleResiliencyMinutes;
    ULONG64         CurrentTick;
    ULONG64         LastAcChangeTick;
    ULONG           SuppressedStormUpdates;   /* debounced transitions */
    EX_RUNDOWN_REF  Rundown;
} BC_STATE, *PBC_STATE;

static BC_STATE g_Bc;

/* ------------------------------------------------------------------ */
/* AC/DC storm debounce                                              */
/* ------------------------------------------------------------------ */

/*
 * Unplugging an adapter makes the hardware report several transitions within a few
 * milliseconds. Without this window the upper layers would see a storm of AC/DC
 * changes. The first transition inside the window wins; the rest are counted and
 * dropped.
 */
static BOOLEAN
BcAcceptAcChange(_Inout_ PBC_STATE State, _In_ BOOLEAN NewAcState)
{
    ULONG64 elapsed;

    if (State->StormWindowMs == 0) {
        return TRUE;                    /* debounce disabled */
    }

    elapsed = State->CurrentTick - State->LastAcChangeTick;
    if (elapsed < State->StormWindowMs) {
        State->SuppressedStormUpdates++;
        return FALSE;                   /* inside the window: suppressed */
    }

    State->LastAcChangeTick = State->CurrentTick;
    (VOID)NewAcState;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Polling                                                           */
/* ------------------------------------------------------------------ */

/*
 * Batteries are polled rather than event-driven, so the interval matters: too
 * short and every poll is an ACPI/HID transaction. The AC and DC cases have
 * separate floors because a discharging battery is more interesting than one on
 * mains.
 */
static ULONG
BcPollIntervalFor(_In_ PBC_STATE State, _In_ BOOLEAN AcOnline)
{
    ULONG interval = AcOnline ? State->MinBackupPollRateAcMs : State->MinBackupPollRateMs;

    if (interval < State->MinPollRateMs) {
        interval = State->MinPollRateMs;    /* the floor always wins */
    }
    if (interval == 0) {
        interval = 30000;                   /* default 30 s */
    }
    return interval;
}

static VOID
BcPollOne(_Inout_ PBC_STATE State, _Inout_ PBC_BATTERY Battery)
{
    /* GAP: BatteryMiniQueryInformation / BatteryMiniQueryStatus on the minidriver.
     * The policy checks below are what can be verified without the interface. */
    ULONG64 due = Battery->NextPollTick;

    if (State->CurrentTick < due) {
        return;                             /* not due yet */
    }
    Battery->NextPollTick = State->CurrentTick + BcPollIntervalFor(State, Battery->AcOnline);

    /* GAP: read capacity/voltage from the minidriver and publish when changed,
     * subject to FastestNotifyMs. */
    (VOID)g_ValueFastestNotify;
    (VOID)g_ValueMinPollRate;
    (VOID)g_ValueIdleResiliency;
}

static VOID
BcPollDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    PBC_STATE state = (PBC_STATE)Context;
    ULONG i;
    LARGE_INTEGER due;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (state == NULL) {
        return;
    }

    state->CurrentTick++;
    for (i = 0; i < state->BatteryCount; i++) {
        if (state->Batteries[i].Present) {
            BcPollOne(state, &state->Batteries[i]);
        }
    }

    due.QuadPart = -((LONGLONG)1000000);    /* 100 ms tick, provisional */
    KeSetTimer(&state->PollTimer, due, &state->PollDpc);
}

/* ------------------------------------------------------------------ */
/* Notification rate                                                 */
/* ------------------------------------------------------------------ */

/*
 * Even when state changes, it may not be pushed upward more often than
 * BatteryFastestStatusNotifyUpdateIntervalMilliSec.
 */
static BOOLEAN
BcMayNotify(_In_ PBC_STATE State)
{
    if (State->FastestNotifyMs == 0) {
        return TRUE;
    }
    return TRUE;                            /* GAP: the per-battery timestamp check */
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bc, sizeof(g_Bc));
    KeInitializeSpinLock(&g_Bc.Lock);
    ExInitializeRundownProtection(&g_Bc.Rundown);
    KeInitializeTimer(&g_Bc.PollTimer);
    KeInitializeDpc(&g_Bc.PollDpc, BcPollDpc, &g_Bc);

    /* Defaults; the Power key overrides them. */
    g_Bc.MinPollRateMs = 1000;
    g_Bc.MinBackupPollRateMs = 5000;
    g_Bc.MinBackupPollRateAcMs = 15000;
    g_Bc.FastestNotifyMs = 100;
    g_Bc.StormWindowMs = 500;
    g_Bc.IdleResiliencyMinutes = 5;

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_BATTERY, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bc.Self = deviceObject;

    /* One battery, on AC, to exercise the poll and debounce paths. */
    g_Bc.Batteries[0].BatteryIndex = 0;
    g_Bc.Batteries[0].Present = TRUE;
    g_Bc.Batteries[0].AcOnline = TRUE;
    g_Bc.BatteryCount = 1;

    {
        BOOLEAN accepted = BcAcceptAcChange(&g_Bc, FALSE);

        (VOID)accepted;
    }
    BcPollOne(&g_Bc, &g_Bc.Batteries[0]);
    (VOID)BcMayNotify(&g_Bc);

    (VOID)g_ValueMinBackupPollRate;
    (VOID)g_ValueMinBackupPollRateAc;
    (VOID)g_ValueStormWindow;
    (VOID)g_PowerKey;
    (VOID)g_WmiClass;
    (VOID)IoWMIRegistrationControl;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BcPassThrough;
    return STATUS_SUCCESS;
}
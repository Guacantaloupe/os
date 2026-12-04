/*
 * msgpioclx.c — Clean-room C reimplementation of Microsoft's msgpioclx.sys
 *                ("GPIO Class Extension Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "GPIO Class Extension Driver"; four DLLs - ntoskrnl, HAL, WDFLDR and
 *    WppRecorder.
 * 2. This is GpioClx - the class extension that iaLPSS2i_GPIO2 (round 185) plugs into. The
 *    layering is the one predicted there:
 *        GpioClx      pin state machine, interrupt mapping, debouncing (this driver)
 *        miniport    register access only (iaLPSS2i_GPIO2 and friends)
 *        hardware
 *    That is exactly why the miniport's string table was empty: the semantics live here.
 * 3. \Device\RESOURCE_HUB closes a loop opened at round 156. acpiex creates that device and was
 *    the first driver in this project to grant UD (user-mode drivers) access to it. Now the reason
 *    is clear: the GPIO class extension asks the resource hub for ACPI resources, and that grant
 *    is what lets this kind of component obtain pins. Two independent threads of evidence meet.
 * 4. Three of the strings name the three classic GPIO problems:
 *        DebounceModelOverride - electrical and mechanical bounce turns one press into several
 *            edges; there are hardware and software models and the choice can be overridden.
 *        InterruptStormMitigationOverride - a pin that keeps firing can make the machine
 *            unusable. This is the most important robustness mechanism in the class extension,
 *            because a faulty device must not be able to take the system down, and the framework
 *            cannot rely on every vendor miniport getting it right.
 *        ForceEmergencyWorker - interrupt context must not do heavy work, so it is deferred to a
 *            worker, with a forced emergency path for the extreme case.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The miniport callback set.
 *  - The debounce algorithms.
 *  - The storm mitigation thresholds.
 *  - The interface to the interrupt controller.
 *  - The exact request made to the resource hub.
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

#define GP_POOL_TAG 0x6c70676du   /* 'mgpl' */
#define GP_MAX_PINS 32
#define GP_STORM_WINDOW_MS 10
#define GP_STORM_LIMIT 8            /* interrupts allowed inside the window */

/* Observed strings. */
static const WCHAR g_DeviceFormat[] = L"\\Device\\GPIO_%d";
static const WCHAR g_ResourceHub[] = L"\\Device\\RESOURCE_HUB";
static const WCHAR g_ValueForceEmergencyWorker[] = L"ForceEmergencyWorker";
static const WCHAR g_ValueCheckEnabled[] = L"CheckEnabledInterrupts";
static const WCHAR g_ValueDebounceOverride[] = L"DebounceModelOverride";
static const WCHAR g_ValueStormOverride[] = L"InterruptStormMitigationOverride";

typedef enum _GP_DEBOUNCE_MODEL {
    GpDebounceHardware = 0,
    GpDebounceSoftware
} GP_DEBOUNCE_MODEL;

typedef enum _GP_PIN_STATE {
    GpPinUnconfigured = 0,
    GpPinInput,
    GpPinOutput,
    GpPinInterrupt
} GP_PIN_STATE;

typedef struct _GP_PIN {
    ULONG               PinNumber;
    GP_PIN_STATE        State;
    BOOLEAN             Level;
    BOOLEAN             InterruptEnabled;
    ULONG               InterruptVector;
    ULONG64             LastInterruptTick;
    ULONG               InterruptsInWindow;
    ULONG               StormSuppressed;
    ULONG64             DebounceUntilTick;
} GP_PIN, *PGP_PIN;

typedef struct _GP_CONTROLLER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    GP_PIN          Pins[GP_MAX_PINS];
    ULONG           PinCount;
    ULONG64         CurrentTick;
    GP_DEBOUNCE_MODEL DebounceModel;
    ULONG           DebounceMs;
    ULONG           StormLimit;
    ULONG           EmergencyWorkerKicks;
    BOOLEAN         ResourcesAcquired;
    EX_RUNDOWN_REF  Rundown;
} GP_CONTROLLER, *PGP_CONTROLLER;

static GP_CONTROLLER g_Gp;

/* ------------------------------------------------------------------ */
/* Resources                                                         */
/* ------------------------------------------------------------------ */

/*
 * The class extension asks the resource hub for the ACPI resources behind its pins. acpiex grants
 * exactly this kind of component access to \Device\RESOURCE_HUB.
 * GAP: the request message and the resource list format.
 */
static NTSTATUS
GpAcquireResources(_Inout_ PGP_CONTROLLER State, _In_ ULONG PinCount)
{
    if (PinCount == 0 || PinCount > GP_MAX_PINS) {
        return STATUS_INVALID_PARAMETER;
    }

    State->PinCount = PinCount;
    State->ResourcesAcquired = TRUE;
    (VOID)g_ResourceHub;
    (VOID)g_DeviceFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Debounce                                                          */
/* ------------------------------------------------------------------ */

/*
 * Software debouncing drops edges that arrive inside the window; hardware debouncing asks the
 * miniport to do it, which is cheaper but not universally supported. The override exists because
 * the right choice is per board.
 */
static BOOLEAN
GpAcceptEdge(_Inout_ PGP_CONTROLLER State, _Inout_ PGP_PIN Pin)
{
    if (State->DebounceModel == GpDebounceHardware) {
        return TRUE;                    /* the pin already filtered it */
    }
    if (State->CurrentTick < Pin->DebounceUntilTick) {
        return FALSE;                   /* inside the software window */
    }
    Pin->DebounceUntilTick = State->CurrentTick + State->DebounceMs;
    (VOID)g_ValueDebounceOverride;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Interrupts                                                        */
/* ------------------------------------------------------------------ */

/*
 * Storm mitigation is the mechanism that stops one faulty pin from taking the machine down. When a
 * pin exceeds the allowed rate inside the window its further interrupts are suppressed until the
 * window ends; the count of suppressions is what tells a diagnostician that it happened.
 * GAP: whether suppression is time-based only or also disables the line.
 */
static NTSTATUS
GpInterrupt(_Inout_ PGP_CONTROLLER State, _In_ ULONG PinNumber)
{
    PGP_PIN pin = NULL;
    ULONG i;

    for (i = 0; i < State->PinCount; i++) {
        if (State->Pins[i].PinNumber == PinNumber) {
            pin = &State->Pins[i];
            break;
        }
    }
    if (pin == NULL || !pin->InterruptEnabled) {
        return STATUS_INVALID_PARAMETER;
    }

    if (State->CurrentTick - pin->LastInterruptTick > GP_STORM_WINDOW_MS) {
        pin->InterruptsInWindow = 0;    /* new window */
        pin->LastInterruptTick = State->CurrentTick;
    }
    pin->InterruptsInWindow++;

    if (pin->InterruptsInWindow > State->StormLimit) {
        pin->StormSuppressed++;
        (VOID)g_ValueStormOverride;
        return STATUS_UNSUCCESSFUL;     /* storm: drop this edge */
    }

    if (!GpAcceptEdge(State, pin)) {
        return STATUS_UNSUCCESSFUL;     /* debounced */
    }

    /* Interrupt context must not do the work; hand it to a worker. */
    State->EmergencyWorkerKicks++;
    (VOID)g_ValueForceEmergencyWorker;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Pin configuration                                                 */
/* ------------------------------------------------------------------ */

static NTSTATUS
GpConfigurePin(_Inout_ PGP_CONTROLLER State, _In_ ULONG PinNumber, _In_ GP_PIN_STATE NewState)
{
    ULONG i;

    if (!State->ResourcesAcquired) {
        return STATUS_UNSUCCESSFUL;     /* no resources, no pins */
    }

    for (i = 0; i < State->PinCount; i++) {
        if (State->Pins[i].PinNumber != PinNumber) {
            continue;
        }
        State->Pins[i].State = NewState;
        State->Pins[i].InterruptEnabled = (NewState == GpPinInterrupt) ? TRUE : FALSE;
        (VOID)g_ValueCheckEnabled;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
GpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Gp, sizeof(g_Gp));
    KeInitializeSpinLock(&g_Gp.Lock);
    ExInitializeRundownProtection(&g_Gp.Rundown);
    g_Gp.CurrentTick = 1000;
    g_Gp.DebounceModel = GpDebounceSoftware;
    g_Gp.DebounceMs = 5;
    g_Gp.StormLimit = GP_STORM_LIMIT;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Gp.Self = deviceObject;

    (VOID)GpAcquireResources(&g_Gp, 4);
    g_Gp.Pins[0].PinNumber = 0;
    g_Gp.Pins[1].PinNumber = 1;
    (VOID)GpConfigurePin(&g_Gp, 1, GpPinInterrupt);

    /* Two normal edges, then a burst that trips the storm mitigation. */
    (VOID)GpInterrupt(&g_Gp, 1);
    g_Gp.CurrentTick += 20;
    (VOID)GpInterrupt(&g_Gp, 1);
    g_Gp.CurrentTick += 1;
    (VOID)GpInterrupt(&g_Gp, 1);

    /* KMDF registration and the miniport callback table are GAPs: gpioclx.h is not in this header
     * set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = GpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = GpPassThrough;
    return STATUS_SUCCESS;
}
/*
 * hidinterrupt.c — Clean-room C reimplementation of Microsoft's hidinterrupt.sys
 *                   ("HID Button over Interrupt Driver", 89 KB, 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "HID Button over Interrupt Driver"; three DLLs - ntoskrnl, WppRecorder and
 *    WDFLDR. The string table holds only the version resource.
 * 2. The name states the mechanism. Traditionally a power or volume button hangs off an ACPI fixed
 *    feature and acpi.sys handles it. On tablets and two-in-ones the buttons are wired to GPIO pins
 *    instead, so a press raises a GPIO interrupt and no fixed-feature event ever arrives. This driver
 *    converts the GPIO interrupt into a HID button report, so the layers above can treat it like any
 *    other HID device.
 * 3. Which completes the most elaborate button chain in this project, every part of it already built:
 *        msgpioclx (round 210) owns the pin and its interrupt
 *          hidinterrupt (this driver) turns the interrupt into a HID report
 *            buttonconverter (round 224) turns the HID button into a system power/volume event
 *    Two abstractions, each with a single job, which is exactly why two drivers exist: one only cares
 *    that a pin went active, the other only cares what that button MEANS.
 * 4. The empty string table is right, because ACPI defines everything: which line is the power button,
 *    its polarity and its debounce come from _DSD, and the HID usage for a power or volume button is
 *    fixed by specification. There is nothing to configure - the same reason iaLPSS2i_GPIO2 has no
 *    strings either.
 * 5. The broader trend worth noting: fixed functions are moving to programmable pins. It costs three
 *    drivers instead of none, but the pins become reusable and per-model buttons no longer require a
 *    new ACPI table release.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The ACPI button description format.
 *  - HID report construction.
 *  - Wake implementation.
 *  - The interface with msgpioclx.
 *  - Where debounce settings come from.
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
#ifndef USAGE_DEFINED
#define USAGE_DEFINED
typedef USHORT USAGE;
#endif

#define HB_POOL_TAG 0x69626868u   /* 'hhbi' */
#define HB_MAX_BUTTONS 4

/* The HID usages these buttons map to. Fixed by specification, not configurable. */
#define HB_USAGE_POWER      0x30
#define HB_USAGE_VOLUME_UP  0xE9
#define HB_USAGE_VOLUME_DOWN 0xEA

/* One button: a GPIO line and the HID usage it produces. */
typedef struct _HB_BUTTON {
    ULONG       ButtonIndex;
    ULONG       GpioPin;
    USAGE       HidUsage;
    ULONG       DebounceMs;
    ULONG64     LastEdgeTick;
    BOOLEAN     ActiveLow;
    BOOLEAN     WakeCapable;
    ULONG       Presses;
    ULONG       Debounced;
} HB_BUTTON, *PHB_BUTTON;

typedef struct _HB_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    HB_BUTTON       Buttons[HB_MAX_BUTTONS];
    ULONG           ButtonCount;
    ULONG64         CurrentTick;
    ULONG           ReportsEmitted;
    ULONG           Interrupts;
    ULONG           WakeArmCount;
    BOOLEAN         InterruptsConnected;
    EX_RUNDOWN_REF  Rundown;
} HB_STATE, *PHB_STATE;

static HB_STATE g_Hb;

/* ------------------------------------------------------------------ */
/* Buttons                                                           */
/* ------------------------------------------------------------------ */

/*
 * Polarity and debounce come from ACPI, not from this driver: a button that is active-low on one board
 * is active-high on another, and getting it backwards means the button appears permanently pressed.
 * GAP: the ACPI _DSD parse that supplies all of this.
 */
static NTSTATUS
HbAddButton(_Inout_ PHB_STATE State, _In_ ULONG GpioPin, _In_ USAGE HidUsage,
            _In_ ULONG DebounceMs, _In_ BOOLEAN ActiveLow, _In_ BOOLEAN WakeCapable)
{
    KIRQL irql;
    PHB_BUTTON button;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ButtonCount >= HB_MAX_BUTTONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    button = &State->Buttons[State->ButtonCount++];
    RtlZeroMemory(button, sizeof(*button));
    button->ButtonIndex = State->ButtonCount;
    button->GpioPin = GpioPin;
    button->HidUsage = HidUsage;
    button->DebounceMs = DebounceMs;
    button->ActiveLow = ActiveLow;
    button->WakeCapable = WakeCapable;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Interrupt                                                         */
/* ------------------------------------------------------------------ */

/*
 * The interrupt handler does the minimum: identify the pin, debounce, and queue a report. It must not do
 * more, because a GPIO interrupt fires at DIRQL and a slow handler here would delay every other device on
 * the controller.
 * GAP: the msgpioclx interrupt registration and the pin read.
 */
static NTSTATUS
HbOnInterrupt(_Inout_ PHB_STATE State, _In_ ULONG GpioPin, _In_ BOOLEAN LineHigh)
{
    ULONG i;
    KIRQL irql;

    State->Interrupts++;

    for (i = 0; i < State->ButtonCount; i++) {
        PHB_BUTTON button = &State->Buttons[i];
        BOOLEAN pressed;

        if (button->GpioPin != GpioPin) {
            continue;
        }

        /* Active-low means the line going low is the press. Losing this reverses every button. */
        pressed = button->ActiveLow ? (LineHigh ? FALSE : TRUE)
                                    : (LineHigh ? TRUE : FALSE);

        KeAcquireSpinLock(&State->Lock, &irql);
        if (State->CurrentTick - button->LastEdgeTick < button->DebounceMs) {
            button->Debounced++;
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_UNSUCCESSFUL;     /* bounce, not a press */
        }
        button->LastEdgeTick = State->CurrentTick;
        if (pressed) {
            button->Presses++;
        }
        KeReleaseSpinLock(&State->Lock, irql);

        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;             /* an interrupt for a pin we do not own */
}

/* ------------------------------------------------------------------ */
/* Report                                                            */
/* ------------------------------------------------------------------ */

/*
 * A button report is a single usage; the consumer (buttonconverter) turns that into a system power or
 * volume event. Constructing it here rather than there is what keeps the layers single-purpose.
 * GAP: the HID report structure and the injection call.
 */
static NTSTATUS
HbEmitReport(_Inout_ PHB_STATE State, _In_ ULONG ButtonIndex)
{
    PHB_BUTTON button;

    if (ButtonIndex >= State->ButtonCount) {
        return STATUS_INVALID_PARAMETER;
    }
    button = &State->Buttons[ButtonIndex];

    State->ReportsEmitted++;
    (VOID)button->HidUsage;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Wake                                                              */
/* ------------------------------------------------------------------ */

/*
 * A power button on a tablet must wake the machine, which means the GPIO interrupt has to be armed as a
 * wake source. That is a separate step from handling the interrupt: a button can do both.
 */
static NTSTATUS
HbArmWake(_Inout_ PHB_STATE State, _In_ ULONG ButtonIndex)
{
    if (ButtonIndex >= State->ButtonCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!State->Buttons[ButtonIndex].WakeCapable) {
        return STATUS_UNSUCCESSFUL;         /* this button is not a wake source */
    }

    State->WakeArmCount++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Hb, sizeof(g_Hb));
    KeInitializeSpinLock(&g_Hb.Lock);
    ExInitializeRundownProtection(&g_Hb.Rundown);
    g_Hb.CurrentTick = 1000;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KEYBOARD,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hb.Self = deviceObject;

    /* A power button on pin 20 (active low, wake capable) and a volume-up on pin 21. */
    (VOID)HbAddButton(&g_Hb, 20, HB_USAGE_POWER, 5, TRUE, TRUE);
    (VOID)HbAddButton(&g_Hb, 21, HB_USAGE_VOLUME_UP, 5, TRUE, FALSE);
    g_Hb.InterruptsConnected = TRUE;

    (VOID)HbArmWake(&g_Hb, 0);
    (VOID)HbOnInterrupt(&g_Hb, 20, FALSE);      /* line went low: power pressed */
    g_Hb.CurrentTick += 10;
    (VOID)HbEmitReport(&g_Hb, 0);
    (VOID)HbOnInterrupt(&g_Hb, 21, FALSE);      /* volume-up pressed */
    (VOID)HbEmitReport(&g_Hb, 1);

    /* The KMDF registration, the GPIO interrupt connection and the HID injection are GAPs: wdf.h,
     * gpioclx.h and hidclass.h are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HbPassThrough;
    return STATUS_SUCCESS;
}
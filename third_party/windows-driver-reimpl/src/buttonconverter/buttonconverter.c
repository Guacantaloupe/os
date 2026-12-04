/*
 * buttonconverter.c — Clean-room C reimplementation of Microsoft's buttonconverter.sys
 *                      ("Button Converter Driver", 88 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Button Converter Driver"; five DLLs - ntoskrnl, HIDPARSE, WppRecorder,
 *    CEA and WDFLDR.
 * 2. A physical button can be represented in two ways: as an ACPI fixed-feature or power/sleep button
 *    event, or as a HID report in the Consumer or Digitizer usage page. Tablets and two-in-ones often
 *    wire their buttons to HID, but the SYSTEM expects ACPI-style events - without the conversion a
 *    power button does nothing and the volume keys are silent. This driver is the translator between
 *    the two.
 * 3. The strings are all practical product requirements:
 *      UseMobileButtonsMapping - the phone-style layout: volume up/down, power, back.
 *      ButtonsToDisableInCS - buttons to disable during CONNECTED STANDBY. This is the most useful of
 *          them: in standby a stray press of power wakes the machine and costs battery, some buttons
 *          should be handled by hardware rather than reported, and volume keys in particular should
 *          not wake a device sitting in a pocket.
 *      \Registry\Machine\SYSTEM\Input\FingerKB - the touch keyboard state, because a button that
 *          switches to the keyboard must be ignored when no touch keyboard is available, or the user
 *          presses it and nothing happens.
 * 4. The CEA import is its THIRD appearance here, after pdc (round 163) and cnghwassist (round 196).
 *    Three domains - power, cryptography and now input - sharing one kernel library confirms what round
 *    197 established: CEA is generic EVENT AGGREGATION, not an energy advisor.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The complete HID-to-system-event mapping.
 *  - How mobile and desktop mappings differ.
 *  - Where the standby suppression is applied.
 *  - How FingerKB availability is judged.
 *  - What CEA is used for here.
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

#define BC_POOL_TAG 0x63746262u   /* 'bbtc' */
#define BC_MAX_BUTTONS 8

/* Observed strings. */
static const WCHAR g_ValueMobileMapping[] = L"UseMobileButtonsMapping";
static const WCHAR g_FingerKbKey[] = L"\\Registry\\Machine\\SYSTEM\\Input\\FingerKB";
static const WCHAR g_ValueButtonsToDisable[] = L"ButtonsToDisableInCS";
static const WCHAR g_ConvertedDevice[] = L"ButtonConverter\\ConvertedDevice";
static const WCHAR g_ValueEnableTestFeatures[] = L"EnableTestFeatures";

/* The buttons this converter knows how to translate. */
typedef enum _BC_BUTTON {
    BcButtonPower = 0,
    BcButtonVolumeUp,
    BcButtonVolumeDown,
    BcButtonWindows,
    BcButtonRotationLock,
    BcButtonBack
} BC_BUTTON;

/* What the system is told, once the HID usage has been mapped. */
typedef enum _BC_SYSTEM_EVENT {
    BcEventPowerButton = 0,
    BcEventVolumeUp,
    BcEventVolumeDown,
    BcEventWindowsKey,
    BcEventRotationLock,
    BcEventBack
} BC_SYSTEM_EVENT;

typedef struct _BC_MAPPING {
    USAGE           HidUsage;
    BC_BUTTON       Button;
    BC_SYSTEM_EVENT Event;
} BC_MAPPING, *PBC_MAPPING;

typedef struct _BC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BC_MAPPING      Mappings[BC_MAX_BUTTONS];
    ULONG           MappingCount;
    ULONG           DisabledInCs;       /* a bitmask of BC_BUTTON */
    ULONG64         CurrentTick;
    ULONG           Conversions;
    ULONG           SuppressedInCs;
    ULONG           SuppressedNoKeyboard;
    BOOLEAN         MobileMapping;
    BOOLEAN         TouchKeyboardAvailable;
    BOOLEAN         ConnectedStandby;
    EX_RUNDOWN_REF  Rundown;
} BC_STATE, *PBC_STATE;

static BC_STATE g_Bc;

/* ------------------------------------------------------------------ */
/* Mapping                                                           */
/* ------------------------------------------------------------------ */

/*
 * Two mappings exist because the button sets differ: a phone has Back and no Windows key, a tablet has
 * a Windows key and a rotation lock. Which one applies is a policy value, not a guess.
 * GAP: the full usage table from the HID consumer page.
 */
static NTSTATUS
BcAddMapping(_Inout_ PBC_STATE State, _In_ USAGE HidUsage, _In_ BC_BUTTON Button,
             _In_ BC_SYSTEM_EVENT Event)
{
    KIRQL irql;
    PBC_MAPPING mapping;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->MappingCount >= BC_MAX_BUTTONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mapping = &State->Mappings[State->MappingCount++];
    mapping->HidUsage = HidUsage;
    mapping->Button = Button;
    mapping->Event = Event;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueMobileMapping;
    (VOID)g_ConvertedDevice;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Conversion                                                        */
/* ------------------------------------------------------------------ */

/*
 * Conversion has three gates, and all of them matter:
 *   1. Is this button suppressed during connected standby? A power press in a pocket must not wake
 *      the machine.
 *   2. Does the button need a touch keyboard that is not there? Then pressing it would do nothing.
 *   3. Otherwise translate and report.
 * GAP: the actual report to the input stack.
 */
static NTSTATUS
BcConvert(_Inout_ PBC_STATE State, _In_ USAGE HidUsage, _Out_ BC_SYSTEM_EVENT* Event)
{
    ULONG i;

    for (i = 0; i < State->MappingCount; i++) {
        PBC_MAPPING mapping = &State->Mappings[i];

        if (mapping->HidUsage != HidUsage) {
            continue;
        }

        /* Gate 1: standby suppression. */
        if (State->ConnectedStandby && (State->DisabledInCs & (1u << (ULONG)mapping->Button)) != 0) {
            State->SuppressedInCs++;
            (VOID)g_ValueButtonsToDisable;
            return STATUS_UNSUCCESSFUL;
        }

        /* Gate 2: a keyboard-switch button with no touch keyboard. */
        if (mapping->Button == BcButtonBack && !State->TouchKeyboardAvailable) {
            State->SuppressedNoKeyboard++;
            (VOID)g_FingerKbKey;
            return STATUS_UNSUCCESSFUL;
        }

        *Event = mapping->Event;
        State->Conversions++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;         /* not a button this driver translates */
}

/* ------------------------------------------------------------------ */
/* Policy                                                            */
/* ------------------------------------------------------------------ */

static VOID
BcSetConnectedStandby(_Inout_ PBC_STATE State, _In_ BOOLEAN InStandby)
{
    State->ConnectedStandby = InStandby;
    (VOID)g_ValueEnableTestFeatures;
}

static VOID
BcSetTouchKeyboard(_Inout_ PBC_STATE State, _In_ BOOLEAN Available)
{
    State->TouchKeyboardAvailable = Available;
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
    BC_SYSTEM_EVENT event = BcEventPowerButton;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bc, sizeof(g_Bc));
    KeInitializeSpinLock(&g_Bc.Lock);
    ExInitializeRundownProtection(&g_Bc.Rundown);
    g_Bc.CurrentTick = 1000;
    g_Bc.MobileMapping = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KEYBOARD,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bc.Self = deviceObject;

    /* Power, volume and back; the back button needs a keyboard, and power is suppressed in standby. */
    (VOID)BcAddMapping(&g_Bc, 0x30, BcButtonPower, BcEventPowerButton);
    (VOID)BcAddMapping(&g_Bc, 0xE9, BcButtonVolumeUp, BcEventVolumeUp);
    (VOID)BcAddMapping(&g_Bc, 0xEA, BcButtonVolumeDown, BcEventVolumeDown);
    (VOID)BcAddMapping(&g_Bc, 0x224, BcButtonBack, BcEventBack);
    g_Bc.DisabledInCs = (1u << (ULONG)BcButtonPower);

    (VOID)BcConvert(&g_Bc, 0xE9, &event);            /* volume: converted */
    BcSetConnectedStandby(&g_Bc, TRUE);
    (VOID)BcConvert(&g_Bc, 0x30, &event);            /* power in standby: suppressed */
    BcSetConnectedStandby(&g_Bc, FALSE);
    BcSetTouchKeyboard(&g_Bc, FALSE);
    (VOID)BcConvert(&g_Bc, 0x224, &event);           /* back with no keyboard: suppressed */

    /* The KMDF registration, the HID client interface and the input report path are GAPs: wdf.h,
     * hidclass.h and the button report structures are not in this header set, so they are recorded
     * rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BcPassThrough;
    return STATUS_SUCCESS;
}
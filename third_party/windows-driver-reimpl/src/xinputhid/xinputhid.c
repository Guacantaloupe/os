/*
 * xinputhid.c — Clean-room C reimplementation of Microsoft's xinputhid.sys
 *                ("XINPUT filter driver for HID", 128 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "XINPUT filter driver for HID"; four DLLs - ntoskrnl, HAL, HIDPARSE and WDFLDR.
 * 2. It is a translator between two input models. XInput is a fixed structure - a button bitmap, two 16-bit sticks and two
 *    8-bit triggers - while a modern gamepad is a standard HID device reporting usages from the Generic Desktop page. The
 *    filter makes the HID pad look like an XInput pad, so games that only speak XInput still work.
 *    It is the sixth translator in this project, after bthmodem, circlass, afunix, ndproxy and usbd.
 * 3. &IG_00 is the identification string: IG for Input Gamepad, matched in the hardware id so that a pad recognised as
 *    Xbox-like gets the translation and anything else is treated as ordinary HID.
 * 4. The truncated guid "-0000-1000-8000-00805f9b34fb}" is the Bluetooth SIG base UUID, so this filter also covers
 *    Bluetooth gamepads - the first appearance of that base UUID in this project.
 * 5. BackgroundInput under SOFTWARE\Microsoft\GameInput is a UWP permission: whether an application may receive gamepad
 *    input while it is not in the foreground. It has to exist because a background game must not react to your controller
 *    while you play something else. That is a policy and a security question at once, the same kind of question as
 *    msgpiowin32's ButtonDeviceExclusiveAccess: who may see an input device needs stating explicitly.
 * 6. The judgement worth recording is about compatibility layers. Flattening rich input into XInput keeps old games
 *    running and wastes new hardware: haptic triggers and gyroscopes cannot be expressed. Windows later added
 *    Windows.Gaming.Input for exactly that reason, but XInput stayed because games depend on it - so three layers now
 *    coexist, HID underneath, XInput as the old abstraction, GameInput as the new one.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The HID-to-XInput mapping table.
 *  - Force feedback.
 *  - What identifies a pad as Xbox-like.
 *  - The Bluetooth base UUID match.
 *  - The background input policy.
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

#define XH_POOL_TAG 0x68697878u   /* 'xxih' */
#define XH_MAX_PADS 4

/* Observed strings. */
static const WCHAR g_XboxIdPrefix[] = L"&IG_00";
static const WCHAR g_BluetoothBaseUuidTail[] = L"-0000-1000-8000-00805f9b34fb}";
static const WCHAR g_GameInputKey[] = L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\GameInput";
static const WCHAR g_ValueBackgroundInput[] = L"BackgroundInput";
static const WCHAR g_ValueDevicePropertyFlags[] = L"DevicePropertyFlags";

/* XInput's fixed state: what every game expects and what no modern pad actually reports. */
typedef struct _XH_XINPUT_STATE {
    USHORT  Buttons;                /* a bitmap: 16 buttons, no room for more */
    UCHAR   LeftTrigger;            /* 0..255 */
    UCHAR   RightTrigger;
    SHORT   LeftStickX;
    SHORT   LeftStickY;             /* signed 16-bit: the whole vocabulary */
    SHORT   RightStickX;
    SHORT   RightStickY;
} XH_XINPUT_STATE, *PXH_XINPUT_STATE;

/* One gamepad, as HID presents it and as XInput needs it. */
typedef struct _XH_PAD {
    ULONG           PadIndex;
    BOOLEAN         IsXboxLike;     /* &IG_00 matched */
    BOOLEAN         IsBluetooth;    /* base UUID present */
    BOOLEAN         BackgroundInputAllowed;
    XH_XINPUT_STATE State;
    ULONG           ReportsTranslated;
    ULONG           RumbleCommands;
    ULONG           DroppedReports; /* arrived while backgrounded without permission */
} XH_PAD, *PXH_PAD;

typedef struct _XH_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    XH_PAD          Pads[XH_MAX_PADS];
    ULONG           PadCount;
    BOOLEAN         Foreground;
    ULONG           Translations;
    ULONG           BackgroundBlocks;
    EX_RUNDOWN_REF  Rundown;
} XH_STATE, *PXH_STATE;

static XH_STATE g_Xh;

/* ------------------------------------------------------------------ */
/* Identification                                                    */
/* ------------------------------------------------------------------ */

/*
 * Only a pad whose id carries the prefix is treated as Xbox-like; everything else is left alone as ordinary HID. Guessing
 * would break third-party pads that follow HID correctly but map differently.
 * GAP: the full hardware id format.
 */
static NTSTATUS
XhRegisterPad(_Inout_ PXH_STATE State, _In_ BOOLEAN IsXboxLike, _In_ BOOLEAN IsBluetooth,
              _Out_ PULONG PadIndex)
{
    KIRQL irql;
    PXH_PAD pad;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PadCount >= XH_MAX_PADS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    pad = &State->Pads[State->PadCount++];
    RtlZeroMemory(pad, sizeof(*pad));
    pad->PadIndex = State->PadCount;
    pad->IsXboxLike = IsXboxLike;
    pad->IsBluetooth = IsBluetooth;
    pad->BackgroundInputAllowed = FALSE;    /* no input while backgrounded by default */
    KeReleaseSpinLock(&State->Lock, irql);

    *PadIndex = pad->PadIndex;
    if (IsXboxLike) {
        (VOID)g_XboxIdPrefix;
    }
    if (IsBluetooth) {
        (VOID)g_BluetoothBaseUuidTail;
    }
    (VOID)g_ValueDevicePropertyFlags;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Translation                                                       */
/* ------------------------------------------------------------------ */

/*
 * The mapping compresses whatever the pad reports into XInput's vocabulary: 16 buttons, two sticks and two triggers.
 * Anything the pad has beyond that - a gyroscope, a haptic trigger, a touchpad - has nowhere to go, which is the
 * compatibility layer's cost stated plainly.
 * GAP: the real usage-to-button mapping, which differs per pad family.
 */
static NTSTATUS
XhTranslateReport(_Inout_ PXH_STATE State, _In_ ULONG PadIndex, _In_ USHORT HidButtons,
                  _In_ UCHAR LeftTrigger, _In_ UCHAR RightTrigger,
                  _In_ SHORT LeftX, _In_ SHORT LeftY, _In_ SHORT RightX, _In_ SHORT RightY)
{
    PXH_PAD pad = NULL;
    ULONG i;

    for (i = 0; i < State->PadCount; i++) {
        if (State->Pads[i].PadIndex == PadIndex) {
            pad = &State->Pads[i];
            break;
        }
    }
    if (pad == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    /* A backgrounded game does not get input unless the policy says it may. */
    if (!State->Foreground && !pad->BackgroundInputAllowed) {
        pad->DroppedReports++;
        State->BackgroundBlocks++;
        return STATUS_UNSUCCESSFUL;
    }

    pad->State.Buttons = HidButtons;
    pad->State.LeftTrigger = LeftTrigger;
    pad->State.RightTrigger = RightTrigger;
    pad->State.LeftStickX = LeftX;
    pad->State.LeftStickY = LeftY;
    pad->State.RightStickX = RightX;
    pad->State.RightStickY = RightY;

    pad->ReportsTranslated++;
    State->Translations++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Force feedback                                                    */
/* ------------------------------------------------------------------ */

/*
 * Rumble goes the other way: an XInput vibration command becomes a HID output report. This is the only path where the
 * filter sends to the device rather than receiving from it.
 */
static NTSTATUS
XhRumble(_Inout_ PXH_STATE State, _In_ ULONG PadIndex, _In_ UCHAR LowFrequency,
         _In_ UCHAR HighFrequency)
{
    ULONG i;

    for (i = 0; i < State->PadCount; i++) {
        if (State->Pads[i].PadIndex != PadIndex) {
            continue;
        }
        if (!State->Pads[i].IsXboxLike) {
            return STATUS_UNSUCCESSFUL;     /* a plain HID pad has no agreed rumble report */
        }
        State->Pads[i].RumbleCommands++;
        (VOID)LowFrequency;
        (VOID)HighFrequency;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Policy                                                            */
/* ------------------------------------------------------------------ */

/*
 * Who may see the pad while it is in the background is an explicit decision, not a default. A game that keeps reacting
 * to your controller while you play something else is a bug with a policy cause.
 */
static NTSTATUS
XhSetBackgroundInput(_Inout_ PXH_STATE State, _In_ ULONG PadIndex, _In_ BOOLEAN Allowed)
{
    ULONG i;

    for (i = 0; i < State->PadCount; i++) {
        if (State->Pads[i].PadIndex != PadIndex) {
            continue;
        }
        State->Pads[i].BackgroundInputAllowed = Allowed;
        (VOID)g_GameInputKey;
        (VOID)g_ValueBackgroundInput;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
XhSetForeground(_Inout_ PXH_STATE State, _In_ BOOLEAN Foreground)
{
    State->Foreground = Foreground;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
XhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG padIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Xh, sizeof(g_Xh));
    KeInitializeSpinLock(&g_Xh.Lock);
    ExInitializeRundownProtection(&g_Xh.Rundown);
    g_Xh.Foreground = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KEYBOARD,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Xh.Self = deviceObject;

    /* An Xbox-like pad over Bluetooth: the prefix and the base UUID both present. */
    (VOID)XhRegisterPad(&g_Xh, TRUE, TRUE, &padIndex);
    (VOID)XhTranslateReport(&g_Xh, padIndex, 0x1000, 0, 0, 0, 0, 0, 0);
    (VOID)XhRumble(&g_Xh, padIndex, 200, 100);

    /* Move to the background without permission: the next report is dropped, as it should be. */
    XhSetForeground(&g_Xh, FALSE);
    (VOID)XhTranslateReport(&g_Xh, padIndex, 0x0001, 0, 0, 0, 0, 0, 0);
    (VOID)XhSetBackgroundInput(&g_Xh, padIndex, TRUE);

    /* The KMDF registration and the HIDCLASS filter attachment are GAPs: wdf.h, hidclass.h and the HID headers are not in
     * this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = XhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = XhPassThrough;
    return STATUS_SUCCESS;
}
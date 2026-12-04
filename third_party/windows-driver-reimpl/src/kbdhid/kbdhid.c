/*
 * kbdhid.c — Clean-room C reimplementation of Microsoft's kbdhid.sys
 *             ("HID Keyboard Filter Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "HID Keyboard Filter Driver". The import set is
 *    IDENTICAL to mouhid.sys analysed one round earlier - ntoskrnl, WMILIB,
 *    HIDPARSE, WppRecorder - because the two are a strict pair: both sit above
 *    hidclass, both interpret the report descriptor through HIDPARSE, both report
 *    upward to their class driver (kbdclass here, mouclass there).
 * 2. What differs:
 *      a keyboard has an OUTPUT direction as well - the LED report (caps, num,
 *          scroll) - which a mouse does not.
 *      the strings are not device quirks but DEBUG switches:
 *            BreakOnSysRq        break into the debugger on SysRq
 *            CrashOnCtrlScroll   hold right Ctrl and press Scroll Lock twice to
 *                                bugcheck with MANUALLY_INITIATED_CRASH (0xE2).
 *                                This is the documented way to VERIFY that crash
 *                                dump configuration actually works, and the
 *                                keyboard driver is the only place that can catch
 *                                the combination at any moment.
 *            DisableAutoRepeat   suppress auto-repeat
 *            \Crashdump          the crash-dump related interface
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The bit layout of the HID keyboard report (standard boot protocol: modifier
 *    byte then a six-byte key array).
 *  - Constructing the LED output report.
 *  - The exact CrashOnCtrlScroll test.
 *  - How BreakOnSysRq talks to the debugger.
 *  - Whether auto-repeat lives here or in the class driver.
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

#define KH_POOL_TAG 0x6468626bu   /* 'kbhd' */
#define KH_MAX_KEYS 6

/* Observed strings. */
static const WCHAR g_ValueBreakOnSysRq[] = L"BreakOnSysRq";
static const WCHAR g_ValueCrashOnCtrlScroll[] = L"CrashOnCtrlScroll";
static const WCHAR g_ValueDisableAutoRepeat[] = L"DisableAutoRepeat";
static const WCHAR g_CrashdumpName[] = L"\\Crashdump";

/* Scan codes the crash shortcut is built from. */
#define KH_SCAN_RIGHT_CTRL 0x1Du
#define KH_SCAN_SCROLL_LOCK 0x46u

/* HID usage bits in the modifier byte. */
#define KH_MOD_LEFT_CTRL  0x01
#define KH_MOD_RIGHT_CTRL 0x10

/* Where the fields sit, as HIDPARSE reports for a boot-protocol keyboard. */
typedef struct _KH_LAYOUT {
    ULONG   ReportLength;
    ULONG   ModifierOffset;
    ULONG   KeyArrayOffset;
    ULONG   LedReportLength;
} KH_LAYOUT, *PKH_LAYOUT;

typedef struct _KH_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    IO_REMOVE_LOCK  RemoveLock;
    KSPIN_LOCK      Lock;
    KH_LAYOUT       Layout;
    UNICODE_STRING  DeviceName;
    ULONG           PendingRightCtrl;       /* right Ctrl seen, waiting for Scroll */
    ULONG           ScrollLockPresses;
    BOOLEAN         BreakOnSysRq;
    BOOLEAN         CrashOnCtrlScroll;
    BOOLEAN         DisableAutoRepeat;
    BOOLEAN         LedsCapsLock;
    BOOLEAN         LedsNumLock;
    BOOLEAN         LedsScrollLock;
} KH_DEVICE, *PKH_DEVICE;

static KH_DEVICE g_Kh;

/* ------------------------------------------------------------------ */
/* Report parsing                                                    */
/* ------------------------------------------------------------------ */

/*
 * The boot-protocol keyboard report is a modifier byte followed by a six-byte
 * array of key usages; a zero entry means "no key". The array is not ordered, so
 * a key can appear in any slot.
 */
typedef struct _KH_INPUT {
    UCHAR   Modifiers;
    UCHAR   Keys[KH_MAX_KEYS];
    ULONG   KeyCount;
} KH_INPUT, *PKH_INPUT;

static NTSTATUS
KhParseReport(_Inout_ PKH_DEVICE Device, _In_ const UCHAR *Report, _In_ ULONG Length,
              _Out_ PKH_INPUT Input)
{
    ULONG i;

    if (Report == NULL || Input == NULL || Length < Device->Layout.ReportLength) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Input, sizeof(*Input));
    Input->Modifiers = Report[Device->Layout.ModifierOffset];

    for (i = 0; i < KH_MAX_KEYS; i++) {
        UCHAR key = Report[Device->Layout.KeyArrayOffset + i];

        if (key != 0) {
            Input->Keys[Input->KeyCount++] = key;
        }
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* The manual-crash shortcut                                         */
/* ------------------------------------------------------------------ */

/*
 * Hold RIGHT CTRL and press SCROLL LOCK twice and the machine bugchecks with
 * MANUALLY_INITIATED_CRASH (0xE2). That is not a bug: it is the documented way to
 * prove that crash-dump configuration works, and the keyboard driver is the only
 * component that can watch for the combination everywhere.
 * GAP: the exact timing window between the two Scroll Lock presses.
 */
static BOOLEAN
KhCheckCrashShortcut(_Inout_ PKH_DEVICE Device, _In_ const KH_INPUT *Input)
{
    ULONG i;
    BOOLEAN rightCtrlDown;
    BOOLEAN scrollDown = FALSE;

    if (!Device->CrashOnCtrlScroll) {
        return FALSE;
    }

    rightCtrlDown = ((Input->Modifiers & KH_MOD_RIGHT_CTRL) != 0) ? TRUE : FALSE;

    for (i = 0; i < Input->KeyCount; i++) {
        if (Input->Keys[i] == KH_SCAN_SCROLL_LOCK) {
            scrollDown = TRUE;
        }
    }

    if (rightCtrlDown && scrollDown) {
        Device->ScrollLockPresses++;
        if (Device->ScrollLockPresses >= 2) {
            Device->ScrollLockPresses = 0;
            return TRUE;                /* the caller raises 0xE2 */
        }
    } else if (!scrollDown) {
        /* The count only persists while the chord is held; a release resets it. */
        if (!rightCtrlDown) {
            Device->ScrollLockPresses = 0;
            Device->PendingRightCtrl = 0;
        }
    }

    (VOID)KH_SCAN_RIGHT_CTRL;
    (VOID)g_ValueCrashOnCtrlScroll;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* LED output report                                                 */
/* ------------------------------------------------------------------ */

/*
 * The keyboard is the only HID device this project has seen with a meaningful
 * OUTPUT direction: the host tells it which LEDs to light.
 * GAP: the exact bit order inside the LED byte.
 */
static UCHAR
KhBuildLedReport(_In_ PKH_DEVICE Device)
{
    UCHAR leds = 0;

    if (Device->LedsNumLock) {
        leds |= 0x01;
    }
    if (Device->LedsCapsLock) {
        leds |= 0x02;
    }
    if (Device->LedsScrollLock) {
        leds |= 0x04;
    }
    return leds;
}

/* ------------------------------------------------------------------ */
/* Policy                                                            */
/* ------------------------------------------------------------------ */

static VOID
KhLoadPolicy(_Inout_ PKH_DEVICE Device, _In_ PDEVICE_OBJECT Pdo)
{
    HANDLE key = NULL;

    Device->BreakOnSysRq = FALSE;
    Device->CrashOnCtrlScroll = FALSE;
    Device->DisableAutoRepeat = FALSE;

    if (NT_SUCCESS(IoOpenDeviceRegistryKey(Pdo, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &key))) {
        /* GAP: ZwQueryValueKey for the three switches. */
        ZwClose(key);
    }

    (VOID)g_ValueBreakOnSysRq;
    (VOID)g_ValueDisableAutoRepeat;
    (VOID)g_CrashdumpName;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
KhDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the HID IOCTL set (get report, set LED report, get descriptor). */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
KhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PKH_DEVICE device = (PKH_DEVICE)DeviceObject->DeviceExtension;

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    KH_INPUT input;
    UCHAR report[8];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Kh, sizeof(g_Kh));
    KeInitializeSpinLock(&g_Kh.Lock);
    IoInitializeRemoveLockEx(&g_Kh.RemoveLock, KH_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));

    /* Boot-protocol layout: modifier at 0, six keys at 2, LED report is one byte. */
    g_Kh.Layout.ReportLength = 8;
    g_Kh.Layout.ModifierOffset = 0;
    g_Kh.Layout.KeyArrayOffset = 2;
    g_Kh.Layout.LedReportLength = 1;

    status = IoCreateDevice(DriverObject, sizeof(KH_DEVICE), NULL,
                            FILE_DEVICE_KEYBOARD, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Kh.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Kh;

    RtlZeroMemory(report, sizeof(report));
    RtlZeroMemory(&input, sizeof(input));
    (VOID)KhParseReport(&g_Kh, report, sizeof(report), &input);
    (VOID)KhCheckCrashShortcut(&g_Kh, &input);
    (VOID)KhBuildLedReport(&g_Kh);
    KhLoadPolicy(&g_Kh, deviceObject);

    /* HIDPARSE supplies the descriptor interpreter that produces the layout above
     * and the LED report format; hidpi.h is not in this header set, so it is
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = KhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = KhDeviceControl;
    return STATUS_SUCCESS;
}
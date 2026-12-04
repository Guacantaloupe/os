/*
 * basicdisplay.c — Clean-room C reimplementation of Microsoft's basicdisplay.sys
 *                   ("Microsoft Basic Display Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Basic Display Driver"; FOUR DLLs - ntoskrnl, HAL,
 *    ext-ms-win-ntos-ksr-l1-1-5.dll and watchdog.sys.
 * 2. This is the display half of the no-GPU graphics stack, with basicrender (last round)
 *    as the rendering half: basicrender computes pixels on the CPU, basicdisplay puts them
 *    on the screen through a linear VESA frame buffer. Together they are what draws the
 *    desktop when no real graphics driver is available.
 * 3. The strings give the fallback ladder and the licences it takes:
 *      ForcedVesaMode forces a VESA mode, bypassing ACPI.
 *      BdaDisableAcpi disables the ACPI route entirely and falls back to legacy VESA.
 *      BdaDefaultResolutionOverride overrides the default resolution.
 *      the HardwareInformation.* entries are the most interesting: DacType,
 *      AdapterString, BiosString, MemorySize. These are FABRICATED values. Software checks
 *      those fields and refuses to run when they are absent or nonsensical, so the driver
 *      reports plausible ones. That is the same principle as swenum giving a device an
 *      enumerable name and tsusbhub impersonating a hub: the interface demands the field
 *      exists, even if its content is invented.
 * 4. Two imports carry real weight:
 *      ext-ms-win-ntos-ksr-l1-1-5 is an API SET name (the ext-ms-win- prefix), and ksr is
 *          Kernel Soft Restart - matching the \Callback\SoftRestart string.
 *      watchdog.sys is here because a display driver's failure mode is unique: when it
 *          hangs the user can see NOTHING, not even a bugcheck screen. So it must detect
 *          and reset itself, where an ordinary driver would simply be reloaded. That makes
 *          watchdog the display-side counterpart of basicrender's TdrDelay.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The VESA mode-set path.
 *  - Frame buffer mapping and refresh.
 *  - The watchdog timeout and reset.
 *  - The exact fabricated hardware values.
 *  - The KMD interface to dxgkrnl.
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

#define BD_POOL_TAG 0x64646262u   /* 'bbdd' */
#define BD_MAX_MODES 16

/* Observed strings. */
static const WCHAR g_BasicDisplayKey[] = L"GraphicsDrivers\\BasicDisplay";
static const WCHAR g_ValueForcedVesaMode[] = L"ForcedVesaMode";
static const WCHAR g_ValueBdaResolution[] = L"BdaDefaultResolutionOverride";
static const WCHAR g_ValueBdaDisableAcpi[] = L"BdaDisableAcpi";
static const WCHAR g_SoftRestartCallback[] = L"\\Callback\\SoftRestart";
static const WCHAR g_InfoDacType[] = L"HardwareInformation.DacType";
static const WCHAR g_InfoAdapterString[] = L"HardwareInformation.AdapterString";
static const WCHAR g_InfoBiosString[] = L"HardwareInformation.BiosString";
static const WCHAR g_InfoMemorySize[] = L"HardwareInformation.MemorySize";

/* How the mode gets set: ACPI first, then the legacy route. */
typedef enum _BD_MODESET {
    BdModeSetAcpi = 0,
    BdModeSetVesa
} BD_MODESET;

/* A VESA mode the frame buffer can present. */
typedef struct _BD_MODE {
    ULONG   ModeNumber;
    ULONG   Width;
    ULONG   Height;
    ULONG   BitsPerPixel;
    ULONG64 FrameBufferPhysical;
    ULONG   FrameBufferSize;
    BOOLEAN Valid;
} BD_MODE, *PBD_MODE;

typedef struct _BD_ADAPTER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BD_MODE         Modes[BD_MAX_MODES];
    ULONG           ModeCount;
    BD_MODE         CurrentMode;
    BD_MODESET      ModeSetPath;
    ULONG           ForcedVesaMode;
    ULONG           WatchdogResets;
    ULONG64         WatchdogDeadline;
    ULONG64         CurrentTick;
    BOOLEAN         AcpiDisabled;
    BOOLEAN         AdapterRegistered;
    EX_RUNDOWN_REF  Rundown;
} BD_ADAPTER, *PBD_ADAPTER;

static BD_ADAPTER g_Bd;

/* ------------------------------------------------------------------ */
/* Mode enumeration                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS
BdAddMode(_Inout_ PBD_ADAPTER State, _In_ ULONG ModeNumber, _In_ ULONG Width,
          _In_ ULONG Height, _In_ ULONG BitsPerPixel, _In_ ULONG64 FrameBufferPhysical)
{
    KIRQL irql;
    PBD_MODE mode;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ModeCount >= BD_MAX_MODES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mode = &State->Modes[State->ModeCount++];
    RtlZeroMemory(mode, sizeof(*mode));
    mode->ModeNumber = ModeNumber;
    mode->Width = Width;
    mode->Height = Height;
    mode->BitsPerPixel = BitsPerPixel;
    mode->FrameBufferPhysical = FrameBufferPhysical;
    mode->FrameBufferSize = (Width * Height * BitsPerPixel) / 8;
    mode->Valid = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Mode setting                                                      */
/* ------------------------------------------------------------------ */

/*
 * The ladder is ACPI first, then VESA. BdaDisableAcpi skips the first rung, and
 * ForcedVesaMode pins a specific mode - both exist because some firmware lies about its
 * capabilities, and a display driver that cannot set a mode leaves the user blind.
 */
static NTSTATUS
BdSetMode(_Inout_ PBD_ADAPTER State, _In_ ULONG ModeNumber)
{
    ULONG i;

    for (i = 0; i < State->ModeCount; i++) {
        PBD_MODE mode = &State->Modes[i];

        if (mode->ModeNumber != ModeNumber || !mode->Valid) {
            continue;
        }

        if (!State->AcpiDisabled && State->ForcedVesaMode == 0) {
            /* GAP: the ACPI mode-set path. */
            State->ModeSetPath = BdModeSetAcpi;
        } else {
            /* GAP: the VESA BIOS mode-set, which needs real-mode style execution. */
            State->ModeSetPath = BdModeSetVesa;
        }

        State->CurrentMode = *mode;
        (VOID)g_ValueForcedVesaMode;
        (VOID)g_ValueBdaDisableAcpi;
        (VOID)g_ValueBdaResolution;
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

/* ------------------------------------------------------------------ */
/* Fabricated hardware information                                   */
/* ------------------------------------------------------------------ */

/*
 * These values are invented on purpose. Software inspects them and refuses to run when
 * they are missing, so the basic display adapter reports plausible ones.
 * GAP: the exact strings and sizes the original reports.
 */
static NTSTATUS
BdReportHardwareInfo(_Inout_ PBD_ADAPTER State, _Out_ PVOID Buffer, _In_ ULONG BufferLength)
{
    if (Buffer == NULL || BufferLength == 0) {
        return STATUS_UNSUCCESSFUL;
    }

    (VOID)g_InfoDacType;
    (VOID)g_InfoAdapterString;
    (VOID)g_InfoBiosString;
    (VOID)g_InfoMemorySize;
    (VOID)State;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Watchdog                                                          */
/* ------------------------------------------------------------------ */

/*
 * A hung display driver means the user sees nothing at all - not even the bugcheck. So
 * this driver has to notice its own hang, which is what watchdog.sys is for.
 * GAP: the watchdog registration and the recovery action.
 */
static BOOLEAN
BdWatchdogCheck(_Inout_ PBD_ADAPTER State)
{
    if (State->CurrentTick <= State->WatchdogDeadline) {
        return FALSE;
    }

    State->WatchdogResets++;
    State->WatchdogDeadline = State->CurrentTick + 5000;
    (VOID)g_SoftRestartCallback;
    return TRUE;                        /* the caller resets the adapter */
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Bd, sizeof(g_Bd));
    KeInitializeSpinLock(&g_Bd.Lock);
    ExInitializeRundownProtection(&g_Bd.Rundown);
    g_Bd.CurrentTick = 1000;
    g_Bd.WatchdogDeadline = 6000;

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* video */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bd.Self = deviceObject;

    /* A couple of VESA modes with a linear frame buffer, as the firmware reports them. */
    (VOID)BdAddMode(&g_Bd, 0x4118, 1024, 768, 32, 0xE0000000);
    (VOID)BdAddMode(&g_Bd, 0x411B, 1280, 1024, 32, 0xE0000000);
    (VOID)BdSetMode(&g_Bd, 0x4118);
    (VOID)BdReportHardwareInfo(&g_Bd, NULL, 0);
    (VOID)BdWatchdogCheck(&g_Bd);

    (VOID)g_BasicDisplayKey;
    (VOID)IoWMIRegistrationControl;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BdPassThrough;
    return STATUS_SUCCESS;
}
/*
 * monitor.c — Clean-room C reimplementation of Microsoft's monitor.sys
 *              ("Monitor Driver", 128 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Monitor Driver"; four DLLs - ntoskrnl, watchdog, CEA and WDFLDR.
 * 2. This driver manages the MONITOR's control channel, not pixels: DDC/CI reads the EDID, and MCCS carries brightness,
 *    contrast and colour commands. Compare basicdisplay (round 191), which owns the adapter's frame buffer - that sends
 *    pixels to the panel, this talks to the panel.
 * 3. \brightness and \color are WMI class instance paths, which MonitorWMI confirms, so applications adjust a display
 *    through root\wmi. That is the same shape as pcw exposing counters through an API and mpsdrv exposing firewall
 *    actions as WFP callouts: the driver provides mechanism, the layer above decides policy.
 * 4. BrightnessControl is a capability flag, and it has to be one: an external monitor usually cannot be dimmed by
 *    software because it has physical buttons, while a laptop's internal panel can because its backlight belongs to the
 *    GPU or the EC. The driver must ASK what the device supports rather than assume - the same pattern as nvmedisk
 *    reporting CacheIsPowerProtected before anyone decides whether a write cache is safe.
 * 5. watchdog is imported because the control channel is I2C, and an I2C transaction hangs when the monitor stops
 *    answering or a device holds the bus low. Anything that can hang on the display path must be watched, which is the
 *    same reason basicdisplay and IndirectKmd import it: a blank screen with no evidence is the worst outcome.
 * 6. CEA appears for the FIFTH time - after pdc, cnghwassist, buttonconverter and msgpiowin32 - now in displays, and
 *    TELASSERT for the fifth as well, after ksecdd, hidspi, IntelPMT and bthmini. Five unrelated domains settle both
 *    questions: CEA is a generic event aggregation facility and TELASSERT a shared-header integrity assertion.
 * 7. The wider point: basicdisplay and basicrender send pixels one way, and this driver opens the return channel - what
 *    are you (EDID), what can you do (MCCS capabilities), how bright are you now. That is a monitor turning from a dumb
 *    terminal into a managed device. The price is that DDC/CI implementations vary in quality, with real monitors
 *    timing out or answering MCCS wrongly, so capability detection has to be conservative.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The EDID parse.
 *  - The MCCS command set.
 *  - The full WMI class definitions.
 *  - I2C timing.
 *  - The capability probing strategy.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define MN_POOL_TAG 0x726f6e6du   /* 'mnor' */
#define MN_MAX_MONITORS 4
#define MN_EDID_BYTES 128           /* the base EDID block */

/* Observed strings. */
static const WCHAR g_BrightnessPath[] = L"\\brightness";
static const WCHAR g_ColorPath[] = L"\\color";
static const WCHAR g_BrightnessControl[] = L"BrightnessControl";
static const WCHAR g_WmiNamespace[] = L"MonitorWMI";
static const WCHAR g_TelAssert[] = L"TELASSERT";

/* Which connection this is, because it decides what can be controlled. */
typedef enum _MN_CONNECTION {
    MnConnectionInternal = 0,       /* laptop panel: backlight belongs to the GPU or EC */
    MnConnectionExternalDdc,        /* a DDC/CI capable external monitor */
    MnConnectionExternalDumb        /* external with no MCCS: physical buttons only */
} MN_CONNECTION;

/* The MCCS controls this driver can command. */
typedef struct _MN_CONTROLS {
    ULONG Brightness;               /* 0..100 */
    ULONG Contrast;
    ULONG RedGain;
    ULONG GreenGain;
    ULONG BlueGain;
} MN_CONTROLS, *PMN_CONTROLS;

/* What the monitor says it supports, which is not the same as what it supports well. */
typedef struct _MN_CAPS {
    BOOLEAN Brightness;
    BOOLEAN Contrast;
    BOOLEAN Colour;
    BOOLEAN DdcCi;                  /* the channel itself exists */
} MN_CAPS, *PMN_CAPS;

typedef struct _MN_MONITOR {
    ULONG           MonitorId;
    MN_CONNECTION   Connection;
    MN_CAPS         Caps;
    MN_CONTROLS     Controls;
    UCHAR           Edid[MN_EDID_BYTES];
    USHORT          ManufacturerId;
    USHORT          ProductCode;
    ULONG           ControlsSet;
    ULONG           I2cTimeouts;
    ULONG           WatchdogCheckpoints;
    BOOLEAN         EdidValid;
    BOOLEAN         Present;
} MN_MONITOR, *PMN_MONITOR;

typedef struct _MN_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MN_MONITOR      Monitors[MN_MAX_MONITORS];
    ULONG           MonitorCount;
    ULONG           WmiQueries;
    ULONG           UnsupportedRequests;   /* asked for a control the panel lacks */
    BOOLEAN         WmiReady;
    EX_RUNDOWN_REF  Rundown;
} MN_STATE, *PMN_STATE;

static MN_STATE g_Mn;

/* ------------------------------------------------------------------ */
/* EDID                                                              */
/* ------------------------------------------------------------------ */

/*
 * EDID is how the monitor answers "what are you" - manufacturer, product code, supported timings. The header check
 * matters because a monitor that answers garbage on DDC is common enough that parsing without validation would produce
 * nonsense resolutions.
 * GAP: the full descriptor parse and the extension blocks.
 */
static NTSTATUS
MnReadEdid(_Inout_ PMN_STATE State, _In_ ULONG MonitorId, _In_reads_(MN_EDID_BYTES) const UCHAR *Edid)
{
    PMN_MONITOR monitor = NULL;
    ULONG i;

    if (Edid == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    /* The fixed EDID header: 00 FF FF FF FF FF FF 00. */
    if (Edid[0] != 0x00 || Edid[1] != 0xFF || Edid[2] != 0xFF || Edid[3] != 0xFF ||
        Edid[4] != 0xFF || Edid[5] != 0xFF || Edid[6] != 0xFF || Edid[7] != 0x00) {
        return STATUS_UNSUCCESSFUL;     /* not an EDID: do not pretend it is */
    }

    for (i = 0; i < State->MonitorCount; i++) {
        if (State->Monitors[i].MonitorId == MonitorId) {
            monitor = &State->Monitors[i];
            break;
        }
    }
    if (monitor == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < MN_EDID_BYTES; i++) {
        monitor->Edid[i] = Edid[i];
    }
    /* Manufacturer id is packed as three five-bit letters, in big-endian order. */
    monitor->ManufacturerId = (USHORT)(((Edid[8] << 8) | Edid[9]));
    monitor->ProductCode = (USHORT)(Edid[10] | (Edid[11] << 8));
    monitor->EdidValid = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Capabilities                                                      */
/* ------------------------------------------------------------------ */

/*
 * Capability detection is conservative on purpose. DDC/CI implementations vary: plenty of monitors claim MCCS support
 * and then time out or answer wrongly. Reporting a control as available when it is not produces an application that
 * silently does nothing, which is worse than reporting no support.
 * GAP: the MCCS capability string read (VCP code 0xDF).
 */
static NTSTATUS
MnProbeCapabilities(_Inout_ PMN_STATE State, _In_ ULONG MonitorId, _In_ MN_CONNECTION Connection,
                    _In_ BOOLEAN DdcResponded, _In_ BOOLEAN MccsClaimsBrightness)
{
    PMN_MONITOR monitor = NULL;
    ULONG i;

    for (i = 0; i < State->MonitorCount; i++) {
        if (State->Monitors[i].MonitorId == MonitorId) {
            monitor = &State->Monitors[i];
            break;
        }
    }
    if (monitor == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    monitor->Connection = Connection;
    monitor->Caps.DdcCi = DdcResponded;

    if (Connection == MnConnectionInternal) {
        /* A laptop panel's backlight is ours to control regardless of MCCS. */
        monitor->Caps.Brightness = TRUE;
        monitor->Caps.Contrast = FALSE;     /* no hardware contrast on a panel */
        monitor->Caps.Colour = FALSE;
        return STATUS_SUCCESS;
    }

    if (!DdcResponded) {
        monitor->Caps.Brightness = FALSE;
        monitor->Caps.Contrast = FALSE;
        monitor->Caps.Colour = FALSE;
        return STATUS_UNSUCCESSFUL;         /* no channel, no controls */
    }

    /* Believe only what was actually reported. */
    monitor->Caps.Brightness = MccsClaimsBrightness;
    monitor->Caps.Contrast = MccsClaimsBrightness;
    monitor->Caps.Colour = MccsClaimsBrightness;
    (VOID)g_BrightnessControl;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Controls                                                          */
/* ------------------------------------------------------------------ */

/*
 * Setting a control the monitor does not have is refused rather than accepted and dropped: an application that is told
 * it succeeded will report success to the user while the screen does not change.
 * GAP: the MCCS VCP write over I2C.
 */
static NTSTATUS
MnSetControl(_Inout_ PMN_STATE State, _In_ ULONG MonitorId, _In_ ULONG VcpCode, _In_ ULONG Value)
{
    PMN_MONITOR monitor = NULL;
    ULONG i;

    if (Value > 100) {
        return STATUS_INVALID_PARAMETER;    /* MCCS percentage scale */
    }
    for (i = 0; i < State->MonitorCount; i++) {
        if (State->Monitors[i].MonitorId == MonitorId) {
            monitor = &State->Monitors[i];
            break;
        }
    }
    if (monitor == NULL || !monitor->Present) {
        return STATUS_INVALID_PARAMETER;
    }

    switch (VcpCode) {
    case 0x10:                          /* brightness */
        if (!monitor->Caps.Brightness) {
            State->UnsupportedRequests++;
            return STATUS_NOT_SUPPORTED;
        }
        monitor->Controls.Brightness = Value;
        break;
    case 0x12:                          /* contrast */
        if (!monitor->Caps.Contrast) {
            State->UnsupportedRequests++;
            return STATUS_NOT_SUPPORTED;
        }
        monitor->Controls.Contrast = Value;
        break;
    case 0x16: case 0x18: case 0x1A:    /* red, green, blue gain */
        if (!monitor->Caps.Colour) {
            State->UnsupportedRequests++;
            return STATUS_NOT_SUPPORTED;
        }
        if (VcpCode == 0x16) { monitor->Controls.RedGain = Value; }
        if (VcpCode == 0x18) { monitor->Controls.GreenGain = Value; }
        if (VcpCode == 0x1A) { monitor->Controls.BlueGain = Value; }
        break;
    default:
        State->UnsupportedRequests++;
        return STATUS_NOT_SUPPORTED;
    }

    monitor->ControlsSet++;
    State->Monitors[0].WatchdogCheckpoints++;   /* the I2C wait is the part that can hang */
    (VOID)g_TelAssert;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* WMI                                                               */
/* ------------------------------------------------------------------ */

static NTSTATUS
MnWmiQuery(_Inout_ PMN_STATE State, _In_ ULONG MonitorId, _Out_ PULONG Brightness,
           _Out_ PBOOLEAN SupportsBrightness)
{
    ULONG i;

    for (i = 0; i < State->MonitorCount; i++) {
        PMN_MONITOR monitor = &State->Monitors[i];

        if (monitor->MonitorId != MonitorId) {
            continue;
        }
        State->WmiQueries++;
        *Brightness = monitor->Controls.Brightness;
        *SupportsBrightness = monitor->Caps.Brightness;
        (VOID)g_BrightnessPath;
        (VOID)g_ColorPath;
        (VOID)g_WmiNamespace;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MnPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR edid[MN_EDID_BYTES];
    ULONG brightness = 0;
    BOOLEAN supports = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mn, sizeof(g_Mn));
    KeInitializeSpinLock(&g_Mn.Lock);
    ExInitializeRundownProtection(&g_Mn.Rundown);
    g_Mn.WmiReady = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_VIDEO,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mn.Self = deviceObject;

    /* One internal panel with a valid EDID header, controls probed, brightness set to 60. */
    g_Mn.Monitors[0].MonitorId = 1;
    g_Mn.Monitors[0].Present = TRUE;
    g_Mn.MonitorCount = 1;

    RtlZeroMemory(edid, sizeof(edid));
    edid[0] = 0x00; edid[1] = 0xFF; edid[2] = 0xFF; edid[3] = 0xFF;
    edid[4] = 0xFF; edid[5] = 0xFF; edid[6] = 0xFF; edid[7] = 0x00;
    edid[8] = 0x10; edid[9] = 0xAC;     /* "DEL" style manufacturer code */
    (VOID)MnReadEdid(&g_Mn, 1, edid);
    (VOID)MnProbeCapabilities(&g_Mn, 1, MnConnectionInternal, TRUE, FALSE);
    (VOID)MnSetControl(&g_Mn, 1, 0x10, 60);
    (VOID)MnSetControl(&g_Mn, 1, 0x12, 50);    /* contrast: refused on an internal panel */
    (VOID)MnWmiQuery(&g_Mn, 1, &brightness, &supports);

    /* The KMDF registration and the DDC/CI transport are GAPs: wdf.h and the monitor headers are not in this header set,
     * so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MnPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MnPassThrough;
    return STATUS_SUCCESS;
}
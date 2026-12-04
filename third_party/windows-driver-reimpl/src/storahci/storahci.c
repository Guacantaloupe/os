/*
 * storahci.c — Clean-room C reimplementation of Microsoft's storahci.sys
 *               ("MS AHCI Storport Miniport Driver", 247 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MS AHCI Storport Miniport Driver"; only storport and ntoskrnl are imported. The string table is a set of
 *    failure diagnostics - "Device Start Fail:DET is 4", "Device Start Fail:DET Timeout", "UnsolicitedINT|ResetNotWork",
 *    "PortDriverReset|TotalReset" - which is unusually informative for a storage miniport.
 * 2. In the ATA lineage here this is the modern implementation: atapi, ataport and pciidex form the old stack, amdsata is AMD's AHCI
 *    driver, and this is Microsoft's generic one, the default on essentially every SATA machine since Vista.
 * 3. DET is Device Error Tracking, a field in AHCI's port error register. A value of 4 means the device is present but communication has
 *    failed; 3 means it is present and communicating. So "Device Start Fail:DET is 4" is the driver reporting that it reset the port,
 *    polled the status and error registers, waited for DET to reach 3 and found it stuck at 4. Diagnostics keyed on hardware register
 *    values, with the timeout case as the other way the same wait can fail.
 * 4. UnsolicitedINT means the device raised an interrupt with no command outstanding, which in AHCI points at a misbehaving drive or a
 *    hotplug event - and "ResetNotWork" says the reset did not clear it, which is the point where the driver concludes the drive is gone.
 *    The reset escalation is two-level: PortDriverReset for one port, TotalReset for the whole controller, tried in that order because a
 *    controller reset briefly takes EVERY drive offline and a port reset takes one.
 * 5. ThrottleCount is backoff: when errors accumulate the driver slows the rate at which it issues commands, because retrying fast makes a
 *    failing link worse. Same instinct as rasl2tp's retry budget and TCP's congestion control.
 * 6. The historical significance is that this driver ended the era of loading a storage driver during setup. Before Vista each chipset
 *    vendor supplied its own AHCI driver - iastor, amdsata, nvstor - so an installation could not see the disk without one. Since Vista
 *    any conforming AHCI controller just works. The NVMe story is exactly parallel, and this project has both pairs: storahci versus the
 *    vendor AHCI drivers, stornvme versus a much smaller vendor field.
 * 7. The limitation worth recording is queue depth, because it is what actually bounds performance. AHCI is a 2004 specification with ONE
 *    command queue per port, thirty-two deep, so a single drive's I/O serialises through it even with NCQ reordering. NVMe allows 64K
 *    queues of 64K depth. That, not the command format, is why NVMe saturates PCIe and SATA does not - and it ties together the queue
 *    discussions elsewhere in this project: nvme 64K x 64K, ahci 1 x 32, and Storport's software queue above both.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full AHCI register set.
 *  - NCQ implementation.
 *  - FIS construction.
 *  - Hotplug handling.
 *  - Link power management.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_NOT_CONNECTED
#define STATUS_DEVICE_NOT_CONNECTED ((NTSTATUS)0xC000009FL)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define AH_POOL_TAG 0x68636173u   /* 'sach' */
#define AH_MAX_PORTS 4
#define AH_MAX_COMMANDS 32         /* AHCI: one queue, thirty-two deep */

/* The DET field values AHCI defines for the status register. */
#define AH_DET_NONE        0      /* no device attached */
#define AH_DET_PRESENT     1      /* device present, no communication yet */
#define AH_DET_COMMUNICATING 3    /* present and talking */
#define AH_DET_OFFLINE     4      /* present but communication failed */

/* Observed strings. */
static const WCHAR g_MsgDetIs4[] = L"Device Start Fail:DET is 4";
static const WCHAR g_MsgDetTimeout[] = L"Device Start Fail:DET Timeout";
static const WCHAR g_MsgUnsolicited[] = L"UnsolicitedINT|ResetNotWork";
static const WCHAR g_MsgPortReset[] = L"PortDriverReset|TotalReset";
static const WCHAR g_MsgSurprise[] = L"SurpriseRemove|PowerSetting";
static const WCHAR g_ValueThrottle[] = L"ThrottleCount";
static const WCHAR g_ValueSrbStatus[] = L"SrbStatus";
static const WCHAR g_ValueIoToAta[] = L"IOCTLtoATA finished";

/* Which level of reset is being attempted, in escalation order. */
typedef enum _AH_RESET {
    AhResetNone = 0,
    AhResetPort,                    /* one drive briefly offline */
    AhResetController               /* every drive briefly offline */
} AH_RESET;

typedef struct _AH_PORT {
    ULONG       PortIndex;
    ULONG       Det;                /* the device error tracking field */
    ULONG       ThrottleCount;      /* backoff after errors */
    ULONG       CommandsOutstanding;
    ULONG       Resets;
    ULONG       UnsolicitedInterrupts;
    ULONG       StartFailures;
    BOOLEAN     LinkUp;
    BOOLEAN     SurpriseRemoved;
} AH_PORT, *PAH_PORT;

typedef struct _AH_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AH_PORT         Ports[AH_MAX_PORTS];
    ULONG           PortCount;
    ULONG           ControllerResets;
    ULONG           Timeouts;
    ULONG           LastResetLevel;
    EX_RUNDOWN_REF  Rundown;
} AH_STATE, *PAH_STATE;

static AH_STATE g_Ah;

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
AhAddPort(_Inout_ PAH_STATE State, _Out_ PULONG PortIndex)
{
    KIRQL irql;
    PAH_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= AH_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = State->PortCount;
    port->Det = AH_DET_NONE;
    KeReleaseSpinLock(&State->Lock, irql);

    *PortIndex = port->PortIndex;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Device start                                                      */
/* ------------------------------------------------------------------ */

/*
 * The start sequence is the specification's: reset the port, then poll DET until it reads communicating. Two ways to fail - DET stuck at 4,
 * which means the device answered wrongly or not at all, and simply running out of time. Both are recorded separately because they point
 * at different hardware faults.
 * GAP: the port registers (PxSSTS, PxSERR) and the reset timing.
 */
static NTSTATUS
AhStartDevice(_Inout_ PAH_STATE State, _In_ ULONG PortIndex, _In_ ULONG FinalDet,
              _In_ BOOLEAN TimedOut)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PAH_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }

        if (TimedOut) {
            port->StartFailures++;
            State->Timeouts++;
            port->LinkUp = FALSE;
            (VOID)g_MsgDetTimeout;
            return STATUS_IO_TIMEOUT;
        }

        port->Det = FinalDet;
        if (FinalDet == AH_DET_OFFLINE) {
            /* Present but not communicating: the drive is there and refusing to talk. */
            port->StartFailures++;
            port->LinkUp = FALSE;
            (VOID)g_MsgDetIs4;
            return STATUS_DEVICE_NOT_CONNECTED;
        }
        if (FinalDet != AH_DET_COMMUNICATING) {
            port->LinkUp = FALSE;
            return STATUS_UNSUCCESSFUL;
        }
        port->LinkUp = TRUE;
        (VOID)g_ValueSrbStatus;
        (VOID)g_ValueIoToAta;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Reset escalation                                                  */
/* ------------------------------------------------------------------ */

/*
 * Two levels, cheapest first. A port reset takes one drive offline for a moment; a controller reset takes them all, so it is only reached
 * when the port reset failed - which is exactly what "PortDriverReset|TotalReset" records in the log.
 */
static NTSTATUS
AhPerformReset(_Inout_ PAH_STATE State, _In_ ULONG PortIndex, _Out_ AH_RESET* Level)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PAH_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        port->Resets++;
        port->CommandsOutstanding = 0;

        /* GAP: the port reset sequence and its outcome. */
        if (port->UnsolicitedInterrupts > 0) {
            /* A drive that keeps interrupting unasked and survives a port reset needs more than a port reset. */
            State->ControllerResets++;
            *Level = AhResetController;
            State->LastResetLevel = (ULONG)AhResetController;
            (VOID)g_MsgPortReset;
            return STATUS_SUCCESS;
        }
        *Level = AhResetPort;
        State->LastResetLevel = (ULONG)AhResetPort;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Errors and backoff                                                */
/* ------------------------------------------------------------------ */

/*
 * Backoff, not retry. When errors pile up the driver slows its own command rate, because issuing replacements faster makes a marginal link
 * worse.
 */
static VOID
AhOnError(_Inout_ PAH_STATE State, _In_ ULONG PortIndex, _In_ ULONG ErrorKind)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PAH_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        port->ThrottleCount++;
        (VOID)g_ValueThrottle;
        (VOID)ErrorKind;
        return;
    }
}

/*
 * An interrupt with no command outstanding. Once, it may be a hotplug event; repeatedly, and surviving a reset, it means the drive itself is
 * misbehaving - which is what the combined diagnostic "UnsolicitedINT|ResetNotWork" says.
 */
static VOID
AhOnUnsolicitedInterrupt(_Inout_ PAH_STATE State, _In_ ULONG PortIndex)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex != PortIndex) {
            continue;
        }
        State->Ports[i].UnsolicitedInterrupts++;
        (VOID)g_MsgUnsolicited;
        return;
    }
}

static VOID
AhOnPnPEvent(_Inout_ PAH_STATE State, _In_ ULONG PortIndex, _In_ BOOLEAN SurpriseRemove)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex != PortIndex) {
            continue;
        }
        if (SurpriseRemove) {
            State->Ports[i].SurpriseRemoved = TRUE;
            State->Ports[i].LinkUp = FALSE;
        }
        (VOID)g_MsgSurprise;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS
AhSubmitCommand(_Inout_ PAH_STATE State, _In_ ULONG PortIndex)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PAH_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        if (!port->LinkUp) {
            return STATUS_DEVICE_NOT_CONNECTED;
        }
        /* One queue per port, thirty-two deep: that is AHCI's ceiling and its performance limit. */
        if (port->CommandsOutstanding >= AH_MAX_COMMANDS) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        port->CommandsOutstanding++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portIndex = 0;
    AH_RESET level = AhResetNone;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ah, sizeof(g_Ah));
    KeInitializeSpinLock(&g_Ah.Lock);
    ExInitializeRundownProtection(&g_Ah.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ah.Self = deviceObject;

    /* A drive that starts, an unsolicited interrupt, then a port reset that escalates to a controller reset. */
    (VOID)AhAddPort(&g_Ah, &portIndex);
    (VOID)AhStartDevice(&g_Ah, portIndex, AH_DET_COMMUNICATING, FALSE);
    (VOID)AhSubmitCommand(&g_Ah, portIndex);
    (VOID)AhSubmitCommand(&g_Ah, portIndex);
    AhOnUnsolicitedInterrupt(&g_Ah, portIndex);
    (VOID)AhPerformReset(&g_Ah, portIndex, &level);
    AhOnError(&g_Ah, portIndex, 1);
    AhOnPnPEvent(&g_Ah, portIndex, TRUE);

    /* The AHCI registers, the FIS construction and the Storport callbacks are GAPs: the AHCI specification is not in this header set, so
     * they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AhPassThrough;
    return STATUS_SUCCESS;
}
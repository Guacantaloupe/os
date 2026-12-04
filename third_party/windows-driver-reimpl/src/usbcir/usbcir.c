/*
 * usbcir.c — Clean-room C reimplementation of Microsoft's usbcir.sys
 *              ("USB Consumer IR Driver for eHome", 144 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Consumer IR Driver for eHome"; three DLLs - ntoskrnl, USBD and WDFLDR.
 * 2. It is the transport beneath circlass (round 227): circlass owns what an IR pulse MEANS - raw durations, decoder
 *    configuration - while this driver owns how pulses get in and out of an eHome transceiver over USB. Another
 *    class-plus-transport pair, like USBPORT with its miniports and SerCx with its clients.
 * 3. ForceV1Emulator is the most interesting string, because it implies two generations of eHome hardware and a switch to
 *    make the newer one impersonate the older. Software written against V1 - Media Center in particular - will not accept
 *    the new interface, so the device is forced to behave the old way. It is the eighth downgrade-for-compatibility switch
 *    in this project, after usbflags, usbUpto20, UseLegacyKdnic, BthMiniVerifierDisable, IptIgnoreCheck, IgnoreFlushes and
 *    PCIPHackFlags. New hardware pretending to be old is normal in drivers.
 * 4. The power strings reveal why IR wake is hard. A transceiver must listen for IR while the machine sleeps, wake it on
 *    the power code, and then be ready for I/O - which is what ResumeIODelay covers. AlwaysWakeFully exists because some
 *    devices come back HALF awake, powered but not initialised, and DefaultWakeProtocol picks the encoding the device
 *    matches in hardware. Low power here does not mean "off"; it means "working differently", the same lesson as cad's
 *    power prediction and usbser's selective suspend.
 * 5. The architectural point in DefaultWakeProtocol is worth stating: the system cannot run a decoder while suspended, so
 *    the HARDWARE has to recognise the wake code and raise the interrupt. Intelligence is pushed down because software is
 *    absent - the same reasoning as usbxhci's hardware event rings and nvmedisk trusting the device to report its own
 *    capabilities.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The eHome USB protocol.
 *  - How pulses are packaged over USB.
 *  - The wake encodings.
 *  - V1 versus V2 differences.
 *  - The transmit path.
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

#define UC_POOL_TAG 0x72696375u   /* 'ucir' */
#define UC_MAX_DEVICES 4
#define UC_MAX_PULSES 64

/* Observed strings. */
static const WCHAR g_ValueForceV1[] = L"ForceV1Emulator";
static const WCHAR g_ValueAlwaysWakeFully[] = L"AlwaysWakeFully";
static const WCHAR g_ValueWakeProtocol[] = L"DefaultWakeProtocol";
static const WCHAR g_ValueResumeDelay[] = L"ResumeIODelay";

/* Which generation of eHome hardware this is. */
typedef enum _UC_GENERATION {
    UcGenV1 = 0,                    /* Media Center era */
    UcGenV2                         /* later, more capable */
} UC_GENERATION;

/* The IR encodings a wake code can use. */
typedef enum _UC_PROTOCOL {
    UcProtocolNec = 0,
    UcProtocolRc5,
    UcProtocolRc6,
    UcProtocolSirc
} UC_PROTOCOL;

/* A raw pulse: carrier burst or gap, in microseconds. */
typedef struct _UC_PULSE {
    ULONG   DurationUs;
    BOOLEAN IsCarrier;
} UC_PULSE, *PUC_PULSE;

typedef struct _UC_DEVICE {
    ULONG           DeviceId;
    UC_GENERATION   Generation;
    BOOLEAN         ForcedV1;       /* a V2 device pretending to be V1 */
    UC_PROTOCOL     WakeProtocol;
    ULONG           ResumeDelayMs;
    UC_PULSE        Capture[UC_MAX_PULSES];
    ULONG           Captured;
    ULONG           Transmits;
    ULONG           Wakes;
    ULONG           HalfAwakeEvents; /* came back powered but not initialised */
    BOOLEAN         AlwaysWakeFully;
    BOOLEAN         Suspended;
} UC_DEVICE, *PUC_DEVICE;

typedef struct _UC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UC_DEVICE       Devices[UC_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           DowngradeCount;   /* how often V1 emulation was requested */
    ULONG           ResumeDelaysApplied;
    BOOLEAN         TransportReady;
    EX_RUNDOWN_REF  Rundown;
} UC_STATE, *PUC_STATE;

static UC_STATE g_Uc;

/* ------------------------------------------------------------------ */
/* Devices                                                           */
/* ------------------------------------------------------------------ */

/*
 * A V2 device can be forced into V1 behaviour because the software above it - Media Center in particular - was written
 * against the older interface and will not accept the new one. Eighth downgrade-for-compatibility switch in this project.
 * GAP: the version query and the mode change.
 */
static NTSTATUS
UcAddDevice(_Inout_ PUC_STATE State, _In_ UC_GENERATION Generation, _In_ BOOLEAN ForceV1,
            _In_ UC_PROTOCOL WakeProtocol, _In_ ULONG ResumeDelayMs, _Out_ PULONG DeviceId)
{
    KIRQL irql;
    PUC_DEVICE device;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= UC_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceId = State->DeviceCount;
    device->Generation = Generation;
    /* Emulation only makes sense going backwards. */
    device->ForcedV1 = (Generation == UcGenV2 && ForceV1) ? TRUE : FALSE;
    if (device->ForcedV1) {
        State->DowngradeCount++;
    }
    device->WakeProtocol = WakeProtocol;
    device->ResumeDelayMs = ResumeDelayMs;
    KeReleaseSpinLock(&State->Lock, irql);

    *DeviceId = device->DeviceId;
    (VOID)g_ValueForceV1;
    (VOID)g_ValueWakeProtocol;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Pulses                                                            */
/* ------------------------------------------------------------------ */

/*
 * Capture hands the durations upward untouched; interpretation belongs to circlass and beyond, which is what lets a user
 * teach a new remote without a driver change.
 */
static NTSTATUS
UcCapture(_Inout_ PUC_STATE State, _In_ ULONG DeviceId, _In_reads_(Count) const UC_PULSE *Pulses,
          _In_ ULONG Count)
{
    PUC_DEVICE device = NULL;
    ULONG i;

    if (Pulses == NULL || Count == 0 || Count > UC_MAX_PULSES) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceId == DeviceId) {
            device = &State->Devices[i];
            break;
        }
    }
    if (device == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    /* A half-awake device produces garbage pulses; refuse rather than pass them on. */
    if (device->Suspended) {
        return STATUS_UNSUCCESSFUL;
    }

    RtlCopyMemory(device->Capture, Pulses, Count * sizeof(UC_PULSE));
    device->Captured = Count;
    return STATUS_SUCCESS;
}

static NTSTATUS
UcTransmit(_Inout_ PUC_STATE State, _In_ ULONG DeviceId, _In_ ULONG PulseCount)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PUC_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId) {
            continue;
        }
        if (PulseCount == 0 || PulseCount > UC_MAX_PULSES) {
            return STATUS_INVALID_PARAMETER;
        }
        /* GAP: the USB command that makes the transceiver emit the pulses. */
        device->Transmits++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Wake                                                              */
/* ------------------------------------------------------------------ */

/*
 * The system cannot run a decoder while suspended, so the transceiver itself must recognise the wake code and raise the
 * interrupt. Intelligence pushed into hardware because software is not there - the same reasoning as usbxhci's hardware
 * event rings.
 * GAP: the device-side programming of the wake pattern.
 */
static NTSTATUS
UcProgramWake(_Inout_ PUC_STATE State, _In_ ULONG DeviceId)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceId != DeviceId) {
            continue;
        }
        State->Devices[i].Suspended = TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Resume is where half-awake devices cause trouble: some come back powered but not initialised, and reading pulses from
 * them yields nonsense. AlwaysWakeFully forces a complete power cycle instead.
 */
static NTSTATUS
UcResume(_Inout_ PUC_STATE State, _In_ ULONG DeviceId, _In_ BOOLEAN ReportedReady)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PUC_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId) {
            continue;
        }
        if (!ReportedReady) {
            device->HalfAwakeEvents++;
            if (!device->AlwaysWakeFully) {
                return STATUS_UNSUCCESSFUL;     /* refuse to hand up data from an uninitialised device */
            }
            /* GAP: the forced power cycle. */
        }
        device->Suspended = FALSE;
        device->Wakes++;
        State->ResumeDelaysApplied++;
        (VOID)g_ValueResumeDelay;
        (VOID)g_ValueAlwaysWakeFully;
        (VOID)device->ResumeDelayMs;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UC_PULSE pulses[4];
    ULONG deviceId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uc, sizeof(g_Uc));
    KeInitializeSpinLock(&g_Uc.Lock);
    ExInitializeRundownProtection(&g_Uc.Rundown);
    g_Uc.TransportReady = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Uc.Self = deviceObject;

    /* A V2 transceiver forced back to V1 for Media Center, waking on NEC with a 50 ms resume delay. */
    (VOID)UcAddDevice(&g_Uc, UcGenV2, TRUE, UcProtocolNec, 50, &deviceId);
    g_Uc.Devices[0].AlwaysWakeFully = TRUE;

    RtlZeroMemory(pulses, sizeof(pulses));
    pulses[0].DurationUs = 9000;
    pulses[0].IsCarrier = TRUE;
    pulses[1].DurationUs = 4500;
    (VOID)UcCapture(&g_Uc, deviceId, pulses, 2);
    (VOID)UcTransmit(&g_Uc, deviceId, 2);
    (VOID)UcProgramWake(&g_Uc, deviceId);
    (VOID)UcResume(&g_Uc, deviceId, TRUE);

    /* The KMDF registration and the USBD interface are GAPs: wdf.h and usbdlib.h are not in this header set, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UcPassThrough;
    return STATUS_SUCCESS;
}
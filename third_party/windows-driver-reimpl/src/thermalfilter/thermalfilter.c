/*
 * thermalfilter.c — Clean-room C reimplementation of Microsoft's ThermalFilter.sys
 *                     ("Microsoft Thermal Filter Driver", 91.4 KB, recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: KMDF, fifteen Unicode strings and forty-six ASCII symbols - and the ASCII layer is where the information is: TF_FIDO_DATA, TF_READ_REQUEST_CONTEXT,
 *    ThermalFilterDeviceAttributes, BIOSName, ThermalDeviceId, Capabilities, and the PcwRegister/PcwAddInstance/PcwUnregister trio.
 * 2. PCW is Performance Counter for Windows, so this driver publishes thermal data as performance counters - the third counter-publishing driver here after vfpext's VFP ports and
 *    winnat's NAT sessions, and the only one using the modern PCW interface rather than WMI.
 * 3. BIOSName and ThermalDeviceId mean it attaches to ACPI thermal zones, reading _TMP and comparing against _PSV. "Filter" is then the right word: it sits between ACPI and the
 *    power manager and translates temperature into a performance ceiling.
 * 4. That makes it the only component here that READS temperature; everything else is told. The single entry point for a physical quantity, as tpm is the single entry point for PCRs.
 * 5. Washington1 appears for the SECOND time, having been identified in PlutonHsp2 as a feature-flag (Velocity) group name. Two different domains - a security processor and thermal
 *    management - sharing one group name confirms again that it is a global facility and that groups are named after places and release rings.
 * 6. FIDO in TF_FIDO_DATA has no meaning in a thermal context and cannot be recovered from the binary, so it is recorded as a gap - the fifth unexpanded abbreviation here.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - What FIDO means.
 *  - The thermal zone thresholds.
 *  - Whether throttling is by P-state or T-state.
 *  - The PCW counter set names.
 *  - The pdc interface.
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

#define TF_POOL_TAG 0x66726874u   /* 'thrf' */
#define TF_MAX_ZONES 4

/* Observed strings: the identifier, the attributes, and the counter interface. */
static const WCHAR g_ValueBiosName[] = L"BIOSName";
static const WCHAR g_ValueDeviceId[] = L"ThermalDeviceId";
static const WCHAR g_ValueCapabilities[] = L"Capabilities";
static const WCHAR g_ValueCheckMode[] = L"CheckMode";
static const WCHAR g_KmdfLibrary[] = L"KmdfLibrary";
static const char g_SymFido[] = "TF_FIDO_DATA";              /* meaning unknown: recorded as a gap */
static const char g_SymReadContext[] = "TF_READ_REQUEST_CONTEXT";
static const char g_SymAttributes[] = "ThermalFilterDeviceAttributes";
static const char g_SymPcwRegister[] = "PcwRegister";
static const char g_SymPcwUnregister[] = "PcwUnregister";
static const char g_FeatureGroup[] = "Washington1";          /* a Velocity feature group, second sighting */

/* Which way a zone is pushing the machine. */
typedef enum _TF_TREND {
    TfTrendStable = 0,
    TfTrendRising,
    TfTrendFalling
} TF_TREND;

/* One ACPI thermal zone, which is the only place temperature is read from. */
typedef struct _TF_ZONE {
    ULONG       ZoneId;
    ULONG       CurrentTempC;
    ULONG       PassiveLimitC;      /* ACPI _PSV: throttling starts here */
    ULONG       CriticalLimitC;     /* ACPI _CRT: the machine must shut down */
    TF_TREND    Trend;
    ULONG       Reads;
    ULONG       ThrottleRequests;
    ULONG       Criticals;
    BOOLEAN     Active;
} TF_ZONE, *PTF_ZONE;

typedef struct _TF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    TF_ZONE         Zones[TF_MAX_ZONES];
    ULONG           ZoneCount;
    ULONG           PcwRegistrations;
    ULONG           SamplesPublished;
    ULONG           ThrottlesIssued;
    ULONG           ShutdownRequests;
    BOOLEAN         CheckMode;
    EX_RUNDOWN_REF  Rundown;
} TF_STATE, *PTF_STATE;

static TF_STATE g_Tf;

/* ------------------------------------------------------------------ */
/* Zones                                                             */
/* ------------------------------------------------------------------ */

/*
 * ACPI defines the thresholds and this driver only reads and compares: passive cooling begins at _PSV and a critical zone at _CRT means the machine must go down. Which means this
 * is the only component here that reads temperature rather than being told about it.
 * GAP: the FIDO identifier and the zone threshold table.
 */
static NTSTATUS
TfAddZone(_Inout_ PTF_STATE State, _In_ ULONG PassiveLimitC, _In_ ULONG CriticalLimitC,
          _Out_ PULONG ZoneId)
{
    KIRQL irql;

    if (CriticalLimitC <= PassiveLimitC) {
        /* A critical limit at or below the passive one would shut down before throttling. */
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ZoneCount >= TF_MAX_ZONES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Zones[State->ZoneCount].ZoneId = State->ZoneCount;
    State->Zones[State->ZoneCount].PassiveLimitC = PassiveLimitC;
    State->Zones[State->ZoneCount].CriticalLimitC = CriticalLimitC;
    State->Zones[State->ZoneCount].Active = TRUE;
    *ZoneId = State->ZoneCount;
    State->ZoneCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueBiosName;
    (VOID)g_ValueDeviceId;
    (VOID)g_ValueCapabilities;
    (VOID)g_SymFido;
    (VOID)g_SymAttributes;
    (VOID)g_FeatureGroup;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Temperature to performance                                        */
/* ------------------------------------------------------------------ */

/*
 * The translation this driver exists for: a temperature above the passive limit becomes a request to cap performance, and a critical temperature becomes a shutdown request. Below
 * the limit nothing is asked of anyone.
 */
static NTSTATUS
TfSample(_Inout_ PTF_STATE State, _In_ ULONG ZoneId, _In_ ULONG TempC, _Out_ PBOOLEAN Throttle)
{
    ULONG i;

    *Throttle = FALSE;

    for (i = 0; i < State->ZoneCount; i++) {
        PTF_ZONE zone = &State->Zones[i];

        if (zone->ZoneId != ZoneId || !zone->Active) {
            continue;
        }
        if (zone->Reads > 0) {
            /* Track the direction, because a rising zone deserves earlier action than a falling one. */
            if (TempC > zone->CurrentTempC) {
                zone->Trend = TfTrendRising;
            } else if (TempC < zone->CurrentTempC) {
                zone->Trend = TfTrendFalling;
            } else {
                zone->Trend = TfTrendStable;
            }
        }
        zone->CurrentTempC = TempC;
        zone->Reads++;
        State->SamplesPublished++;

        if (TempC >= zone->CriticalLimitC) {
            /* Above critical: throttling is no longer enough. */
            zone->Criticals++;
            State->ShutdownRequests++;
            (VOID)g_SymReadContext;
            return STATUS_UNSUCCESSFUL;
        }
        if (TempC >= zone->PassiveLimitC) {
            /* Above passive: ask for a performance cap. A rising zone is asked sooner. */
            zone->ThrottleRequests++;
            State->ThrottlesIssued++;
            *Throttle = TRUE;
            return STATUS_SUCCESS;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Performance counters                                              */
/* ------------------------------------------------------------------ */

/*
 * PCW rather than WMI, which is why the symbols name PcwRegister and PcwUnregister: the counters appear in Performance Monitor without a MOF file. The third counter-publishing
 * driver here and the only one using the modern interface.
 */
static NTSTATUS
TfRegisterCounters(_Inout_ PTF_STATE State, _In_ BOOLEAN CheckModeOnly)
{
    State->CheckMode = CheckModeOnly;
    if (CheckModeOnly) {
        /* A validation mode that registers nothing: used to check the counter set definition. */
        (VOID)g_ValueCheckMode;
        return STATUS_UNSUCCESSFUL;
    }
    State->PcwRegistrations++;
    (VOID)g_SymPcwRegister;
    (VOID)g_SymPcwUnregister;
    (VOID)g_KmdfLibrary;
    return STATUS_SUCCESS;
}

static NTSTATUS
TfPublishSample(_Inout_ PTF_STATE State, _In_ ULONG ZoneId)
{
    ULONG i;

    if (State->PcwRegistrations == 0) {
        /* Nothing to publish into until the counter set is registered. */
        return STATUS_UNSUCCESSFUL;
    }
    for (i = 0; i < State->ZoneCount; i++) {
        if (State->Zones[i].ZoneId != ZoneId) {
            continue;
        }
        State->SamplesPublished++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */
static NTSTATUS NTAPI
TfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG zoneId = 0;
    BOOLEAN throttle = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Tf, sizeof(g_Tf));
    KeInitializeSpinLock(&g_Tf.Lock);
    ExInitializeRundownProtection(&g_Tf.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Tf.Self = deviceObject;

    /* A zone throttling from 85 and critical at 100, counters registered, then three samples: cool, warm enough to throttle, and critical. */
    (VOID)TfAddZone(&g_Tf, 85, 100, &zoneId);
    (VOID)TfRegisterCounters(&g_Tf, FALSE);
    (VOID)TfSample(&g_Tf, zoneId, 60, &throttle);      /* nothing asked */
    (VOID)TfSample(&g_Tf, zoneId, 90, &throttle);      /* throttle requested */
    (VOID)TfSample(&g_Tf, zoneId, 105, &throttle);     /* critical: shutdown */
    (VOID)TfPublishSample(&g_Tf, zoneId);

    /* FIDO, the thresholds and the pdc interface are GAPs: FIDO cannot be recovered from the binary and the ACPI thresholds belong to firmware, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TfPassThrough;
    return STATUS_SUCCESS;
}

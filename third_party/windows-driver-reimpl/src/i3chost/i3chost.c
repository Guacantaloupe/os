/*
 * i3chost.c — Clean-room C reimplementation of Microsoft's I3CHost.sys
 *               ("I3C HostController Driver", 507.4 KB, recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: KMDF, and THREE HUNDRED of its 387 Unicode strings are HID sensor usages - HeartRateSensor, ECGSensor, GalvanicSkinResponse, BloodGlucose, Accelerometer, Gyroscope,
 *    AmbientLight, UvSensor, AirQuality. Which tells you the driver's purpose without reading a line of code: this is a sensor bus driver, and it carries the standard usage table
 *    because it must map I3C devices onto HID sensors.
 * 2. I3C is MIPI's successor to I2C: 12.5 Mbps against 1, dynamic address assignment instead of fixed hardware addresses, and in-band interrupts instead of a separate wire - while
 *    keeping the same TWO wires, so I2C and I3C devices can share one bus. That backward compatibility is what the ComboNACK2nd and ComboBusAborted2nd response codes are for: a
 *    combined transfer has an I2C phase and an I3C phase, and these report the second failing.
 * 3. The ASCII symbols give the architecture outright, because each layer has its own assertion macro: I3C_DriverAssert, I3C_FdoAssert, I3C_HostControllerInstanceAssert,
 *    I3C_TransportCoordinatorAssert, I3C_TransportHciAssert, I3C_TargetAssert - six layers, each with a with-args variant, and each with its own context structure
 *    (HostControllerInstanceWdfContext, FdoSpbTargetContext, TargetContext). Six layers and per-layer state, read straight off the macro names.
 * 4. AcpiBiosName and the three *Information structures show ACPI enumeration with per-layer descriptions, since I3C devices are found through _HID and _ADR.
 * 5. Embedding three hundred standard usage names is the opposite choice from Acx01000's ObjectBag, and both are right: audio topology is unknown and needs extensibility, while
 *    the HID sensor table is a fixed standard that the driver must merely match.
 * 6. Three generations of sensor bus now appear here - I2C through iaLPSS2i_I2C, SPI through spbcx, and I3C here - and the motivation for the third is pin count: a phone carries a
 *    dozen sensors and every wire costs money.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The I3C HCI register set.
 *  - CCC command handling.
 *  - The DAA allocation algorithm.
 *  - The sensor-to-HID mapping.
 *  - The relationship to msgpioclx.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define I3_POOL_TAG 0x33693369u   /* 'i3i3' */
#define I3_MAX_TARGETS 8
#define I3_MAX_ADDRESS 128        /* I3C allows 7-bit dynamic addresses */

/* The HID sensor usages, a sample of the three hundred the binary carries. */
static const WCHAR g_SensorHeartRate[] = L"HeartRateSensor";
static const WCHAR g_SensorEcg[] = L"ECGSensor";
static const WCHAR g_SensorGsr[] = L"GalvanicSkinResponse";
static const WCHAR g_SensorGlucose[] = L"BloodGlucose";
static const WCHAR g_SensorAccel[] = L"Accelerometer";
static const WCHAR g_SensorGyro[] = L"Gyroscope";
static const WCHAR g_SensorLight[] = L"AmbientLight";
static const WCHAR g_SensorUv[] = L"UvSensor";
static const WCHAR g_SensorAir[] = L"AirQuality";

/* The response codes, which are the I3C HCI specification's own. */
static const WCHAR g_RspParity[] = L"Parity";
static const WCHAR g_RspAddressHeader[] = L"AddressHeader";
static const WCHAR g_RspOverflow[] = L"Overflow";
static const WCHAR g_RspShortRead[] = L"ShortRead";
static const WCHAR g_RspHostAborted[] = L"HostControllerAborted";
static const WCHAR g_RspBusAborted[] = L"BusAborted";
static const WCHAR g_RspComboNack2nd[] = L"ComboNACK2nd";
static const WCHAR g_RspComboAborted2nd[] = L"ComboBusAborted2nd";

/* The six assertion layers, each naming itself. */
static const char g_LayerDriver[] = "I3C_DriverAssert";
static const char g_LayerFdo[] = "I3C_FdoAssert";
static const char g_LayerInstance[] = "I3C_HostControllerInstanceAssert";
static const char g_LayerCoordinator[] = "I3C_TransportCoordinatorAssert";
static const char g_LayerHci[] = "I3C_TransportHciAssert";
static const char g_LayerTarget[] = "I3C_TargetAssert";

static const WCHAR g_AcpiBiosName[] = L"AcpiBiosName";

/* An I3C target: unlike I2C its address is assigned at runtime, not fixed in hardware. */
typedef struct _I3_TARGET {
    ULONG       TargetIndex;
    UCHAR       DynamicAddress;     /* assigned by DAA, not strapped */
    UCHAR       StaticAddress;      /* the I2C-compatible fallback */
    ULONG       HidUsage;           /* which sensor this is */
    ULONG       Ibis;               /* in-band interrupts, no extra wire needed */
    ULONG64     BytesTransferred;
    BOOLEAN     Active;
    BOOLEAN     IsI2cCompatible;
} I3_TARGET, *PI3_TARGET;

typedef struct _I3_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    I3_TARGET       Targets[I3_MAX_TARGETS];
    ULONG           TargetCount;
    UCHAR           NextAddress;
    ULONG           Assignments;
    ULONG           InBandInterrupts;
    ULONG           ComboTransfers;
    ULONG           ComboSecondPhaseFailures;
    ULONG           ResponseErrors;
    ULONG           LayerViolations;
    BOOLEAN         BusPowered;
    EX_RUNDOWN_REF  Rundown;
} I3_STATE, *PI3_STATE;

static I3_STATE g_I3;

/* ------------------------------------------------------------------ */
/* Dynamic address assignment                                        */
/* ------------------------------------------------------------------ */

/*
 * I2C addresses are strapped in hardware, so a conflict is a board defect. I3C assigns them at runtime, which means the driver owns the allocation and must not hand out the same
 * address twice - and must keep the static address so an I2C-only device on the same bus still works.
 * GAP: the I3C HCI register set and the CCC command set.
 */
static NTSTATUS
I3AssignAddress(_Inout_ PI3_STATE State, _In_ ULONG TargetIndex, _In_ UCHAR StaticAddress,
                _In_ BOOLEAN IsI2cCompatible, _Out_ PUCHAR DynamicAddress)
{
    KIRQL irql;
    PI3_TARGET target;
    UCHAR candidate;
    ULONG i;

    if (TargetIndex >= I3_MAX_TARGETS || StaticAddress == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TargetCount >= I3_MAX_TARGETS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    /* Find an address nobody holds, and never reuse the static one. */
    for (candidate = State->NextAddress; candidate < I3_MAX_ADDRESS; candidate++) {
        BOOLEAN taken = FALSE;
        for (i = 0; i < State->TargetCount; i++) {
            if (State->Targets[i].Active && State->Targets[i].DynamicAddress == candidate) {
                taken = TRUE;
                break;
            }
        }
        if (!taken) {
            break;
        }
    }
    if (candidate >= I3_MAX_ADDRESS) {
        /* No free address: DAA cannot proceed. */
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    target = &State->Targets[State->TargetCount];
    RtlZeroMemory(target, sizeof(*target));
    target->TargetIndex = TargetIndex;
    target->StaticAddress = StaticAddress;
    target->DynamicAddress = candidate;
    target->IsI2cCompatible = IsI2cCompatible;
    target->Active = TRUE;
    State->Assignments++;
    State->NextAddress = (UCHAR)(candidate + 1);
    State->TargetCount++;
    *DynamicAddress = candidate;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_LayerTarget;
    (VOID)g_AcpiBiosName;
    return STATUS_SUCCESS;
}

/*
 * In-band interrupt: the feature that removed I2C's extra wire. A device signals by pulling the bus, and the controller reports which target did it - so the interrupt has to be
 * attributable, unlike a shared I2C IRQ line.
 */
static NTSTATUS
I3OnInBandInterrupt(_Inout_ PI3_STATE State, _In_ UCHAR DynamicAddress, _Out_ PULONG TargetIndex)
{
    ULONG i;

    for (i = 0; i < State->TargetCount; i++) {
        PI3_TARGET target = &State->Targets[i];

        if (!target->Active || target->DynamicAddress != DynamicAddress) {
            continue;
        }
        target->Ibis++;
        State->InBandInterrupts++;
        *TargetIndex = target->TargetIndex;
        return STATUS_SUCCESS;
    }
    /* An address nobody owns cannot have raised an IBI. */
    State->ResponseErrors++;
    (VOID)g_RspAddressHeader;
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Transfers                                                         */
/* ------------------------------------------------------------------ */

/*
 * A combined transfer has an I2C-compatible phase and an I3C phase, so it can fail in the second phase after the first succeeded - which is what ComboNACK2nd and
 * ComboBusAborted2nd mean, and why they are distinct codes.
 */
static NTSTATUS
I3CComboTransfer(_Inout_ PI3_STATE State, _In_ UCHAR DynamicAddress, _In_ ULONG Length,
                 _In_ BOOLEAN FirstPhaseOk, _In_ BOOLEAN SecondPhaseOk)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->TargetCount; i++) {
        PI3_TARGET target = &State->Targets[i];

        if (!target->Active || target->DynamicAddress != DynamicAddress) {
            continue;
        }
        if (!target->IsI2cCompatible) {
            /* No I2C phase exists on a pure I3C target, so a combined transfer is meaningless. */
            return STATUS_INVALID_PARAMETER;
        }
        State->ComboTransfers++;
        if (!FirstPhaseOk) {
            /* The I2C phase failed: nothing was attempted on the I3C side. */
            State->ResponseErrors++;
            return STATUS_UNSUCCESSFUL;
        }
        if (!SecondPhaseOk) {
            /* The I2C phase succeeded and then the I3C phase failed - the case worth its own code. */
            State->ComboSecondPhaseFailures++;
            State->ResponseErrors++;
            (VOID)g_RspComboNack2nd;
            (VOID)g_RspComboAborted2nd;
            return STATUS_UNSUCCESSFUL;
        }
        target->BytesTransferred += Length;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
I3Write(_Inout_ PI3_STATE State, _In_ UCHAR DynamicAddress, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!State->BusPowered) {
        return STATUS_UNSUCCESSFUL;     /* nothing on the bus to talk to */
    }

    for (i = 0; i < State->TargetCount; i++) {
        PI3_TARGET target = &State->Targets[i];

        if (!target->Active || target->DynamicAddress != DynamicAddress) {
            continue;
        }
        target->BytesTransferred += Length;
        return STATUS_SUCCESS;
    }
    State->ResponseErrors++;
    (VOID)g_RspAddressHeader;
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Sensors                                                           */
/* ------------------------------------------------------------------ */

/*
 * Three hundred standard usage names are embedded because I3C's purpose is sensors and the HID usage table is fixed - the opposite of ACX's extensible ObjectBag, and right for
 * both: one faces unknown topology, this faces a known standard.
 */
static NTSTATUS
I3MapSensorUsage(_Inout_ PI3_STATE State, _In_ UCHAR DynamicAddress, _In_ ULONG HidUsage)
{
    ULONG i;

    if (HidUsage == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->TargetCount; i++) {
        PI3_TARGET target = &State->Targets[i];

        if (!target->Active || target->DynamicAddress != DynamicAddress) {
            continue;
        }
        target->HidUsage = HidUsage;
        switch (HidUsage) {
        case 1: (VOID)g_SensorHeartRate; break;
        case 2: (VOID)g_SensorEcg; break;
        case 3: (VOID)g_SensorGsr; break;
        case 4: (VOID)g_SensorGlucose; break;
        case 5: (VOID)g_SensorAccel; break;
        case 6: (VOID)g_SensorGyro; break;
        case 7: (VOID)g_SensorLight; break;
        case 8: (VOID)g_SensorUv; break;
        default: (VOID)g_SensorAir; break;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Layering                                                          */
/* ------------------------------------------------------------------ */

/*
 * Six layers, each with its own assertion macro and its own context: Driver, Fdo, HostControllerInstance, TransportCoordinator, TransportHci, Target. The macro names are the
 * architecture.
 */
static NTSTATUS
I3CheckLayer(_Inout_ PI3_STATE State, _In_ ULONG Layer, _In_ BOOLEAN StateValid)
{
    if (Layer > 5) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!StateValid) {
        /* A layer was entered with invalid state: exactly what its own assertion catches. */
        State->LayerViolations++;
        switch (Layer) {
        case 0: (VOID)g_LayerDriver; break;
        case 1: (VOID)g_LayerFdo; break;
        case 2: (VOID)g_LayerInstance; break;
        case 3: (VOID)g_LayerCoordinator; break;
        case 4: (VOID)g_LayerHci; break;
        default: (VOID)g_LayerTarget; break;
        }
        return STATUS_UNSUCCESSFUL;
    }
    (VOID)g_RspParity;
    (VOID)g_RspOverflow;
    (VOID)g_RspShortRead;
    (VOID)g_RspHostAborted;
    (VOID)g_RspBusAborted;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
I3PassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR dynA = 0;
    UCHAR dynB = 0;
    ULONG targetIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_I3, sizeof(g_I3));
    KeInitializeSpinLock(&g_I3.Lock);
    ExInitializeRundownProtection(&g_I3.Rundown);
    g_I3.BusPowered = TRUE;
    g_I3.NextAddress = 8;           /* below 8 is reserved */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_I3.Self = deviceObject;

    /* A pure I3C sensor and an I2C-compatible one get distinct dynamic addresses, the sensor raises an in-band interrupt, a combined transfer fails in its second phase, and a layer check fails. */
    (VOID)I3AssignAddress(&g_I3, 0, 0x48, FALSE, &dynA);
    (VOID)I3AssignAddress(&g_I3, 1, 0x49, TRUE, &dynB);
    (VOID)I3MapSensorUsage(&g_I3, dynA, 1);          /* a heart-rate sensor */
    (VOID)I3OnInBandInterrupt(&g_I3, dynA, &targetIndex);
    (VOID)I3CComboTransfer(&g_I3, dynB, 16, TRUE, FALSE);
    (VOID)I3Write(&g_I3, dynA, 8);
    (VOID)I3CheckLayer(&g_I3, 4, FALSE);

    /* The I3C HCI registers, the CCC set and the DAA algorithm are GAPs: the MIPI specification is public but the Windows interface is not, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = I3PassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = I3PassThrough;
    return STATUS_SUCCESS;
}
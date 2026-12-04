/*
 * rhproxy.c — Clean-room C reimplementation of Microsoft's rhproxy.sys
 *              ("ResourceHub Proxy Driver", 140 KB, 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "ResourceHub Proxy Driver"; four DLLs - ntoskrnl, HAL, WppRecorder and WDFLDR.
 * 2. It closes the resource-authorisation chain this project has been tracking: acpiex creates \Device\RESOURCE_HUB and is
 *    the only component granting UD, and five consumers followed - msgpioclx for GPIO, spbcx for SPB, hidspi, sdbus and
 *    qWave. This is the sixth, and unlike the others its NAME says ResourceHub outright: rhproxy is the ResourceHub proxy.
 * 3. PinCount, MaxClockInHz, SupportedDriveModes and SupportedDataBitLengths are a resource's capability set - pins for
 *    GPIO, clock ceiling for SPI and I2C, SPI modes 0 to 3, and data widths of 8, 16 or 32 bits. So this driver translates
 *    the generic resource descriptions in ACPI's _CRS into the concrete bus parameters spbcx and msgpioclx need. That is
 *    why it is a MIDDLEMAN rather than a consumer: acpiex describes, rhproxy translates, the class extensions consume.
 * 4. It makes "Proxy" the fourth distinct meaning in this project: pvhdparser is a remote parsing proxy, ndproxy an
 *    interface proxy, pcip a gatekeeper for writes, and this one a translator of resource descriptions.
 * 5. The %0*I64x format builds an instance path under \Device\RESOURCE_HUB from a 64-bit identifier, because a resource id
 *    is effectively an address or a hash and needs the width.
 * 6. The design principle here is the clearest statement in this project of declarative hardware description: firmware
 *    DECLARES the resources in ACPI, the operating system TRANSLATES them through acpiex and this driver, and drivers CONSUME
 *    the resulting parameters. A new platform needs a new ACPI table rather than new drivers - at the cost of a translation
 *    layer that took six drivers to build. Same family as iaLPSS2i_GPIO2 having no strings because ACPI holds its
 *    parameters, and hidinterrupt getting its button definitions from ACPI too.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full resource descriptor parse.
 *  - The translation rules.
 *  - Caching behaviour.
 *  - The interface to spbcx and msgpioclx.
 *  - How instance paths are built.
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

#define RH_POOL_TAG 0x70687572u   /* 'ruhp' */
#define RH_MAX_RESOURCES 4

/* Observed strings. */
static const WCHAR g_HubDevice[] = L"\\Device\\RESOURCE_HUB";
static const WCHAR g_HubPrefix[] = L"\\Device\\RESOURCE_HUB\\";
static const WCHAR g_ValuePinCount[] = L"PinCount";
static const WCHAR g_ValueMaxClock[] = L"MaxClockInHz";
static const WCHAR g_ValueDriveModes[] = L"SupportedDriveModes";
static const WCHAR g_ValueDataBits[] = L"SupportedDataBitLengths";
static const WCHAR g_InstanceIdFormat[] = L"%0*I64x";

/* What kind of resource a descriptor describes. */
typedef enum _RH_KIND {
    RhKindGpio = 0,                 /* pins */
    RhKindSpi,                      /* clock, modes, data widths */
    RhKindI2c,                      /* clock only */
    RhKindUnknown
} RH_KIND;

/* A translated resource: the concrete parameters a class extension needs. */
typedef struct _RH_RESOURCE {
    ULONG64     ResourceId;         /* the 64-bit instance identifier */
    RH_KIND     Kind;
    ULONG       PinCount;           /* GPIO */
    ULONG       MaxClockHz;         /* SPI and I2C */
    ULONG       DriveModes;         /* SPI: a bitmask of modes 0..3 */
    ULONG       DataBitLengths;     /* SPI: a bitmask of 8, 16, 32 */
    BOOLEAN     Translated;
    BOOLEAN     Cached;
} RH_RESOURCE, *PRH_RESOURCE;

typedef struct _RH_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    RH_RESOURCE     Resources[RH_MAX_RESOURCES];
    ULONG           ResourceCount;
    ULONG           Translations;
    ULONG           CacheHits;
    ULONG           Refusals;       /* a descriptor whose kind cannot be translated */
    BOOLEAN         HubOpen;
    EX_RUNDOWN_REF  Rundown;
} RH_STATE, *PRH_STATE;

static RH_STATE g_Rh;

/* ------------------------------------------------------------------ */
/* Hub                                                               */
/* ------------------------------------------------------------------ */

/*
 * The hub is the only channel: everything this driver knows about hardware came from a descriptor somebody else produced.
 * GAP: the open of \Device\RESOURCE_HUB and the descriptor retrieval.
 */
static NTSTATUS
RhOpenHub(_Inout_ PRH_STATE State)
{
    /* GAP: IoGetDeviceObjectPointer on \Device\RESOURCE_HUB. */
    State->HubOpen = TRUE;
    (VOID)g_HubDevice;
    (VOID)g_HubPrefix;
    (VOID)g_InstanceIdFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Translation                                                       */
/* ------------------------------------------------------------------ */

/*
 * This is the whole job: ACPI describes a resource generically as GpioIo or SpiSerialBus, while spbcx and msgpioclx want
 * numbers - how many pins, what clock, which modes, what data widths. A descriptor whose kind nobody can express is refused
 * rather than guessed at.
 * GAP: the real descriptor grammar.
 */
static NTSTATUS
RhTranslate(_Inout_ PRH_STATE State, _In_ ULONG64 ResourceId, _In_ RH_KIND Kind,
            _In_ ULONG PinCount, _In_ ULONG MaxClockHz, _In_ ULONG DriveModes,
            _In_ ULONG DataBitLengths, _Out_ PULONG ResourceIndex)
{
    KIRQL irql;
    PRH_RESOURCE resource;
    ULONG i;

    if (Kind == RhKindUnknown) {
        State->Refusals++;
        return STATUS_UNSUCCESSFUL;
    }

    /* A descriptor already translated is served from cache: re-parsing ACPI on every access would be wasteful. */
    for (i = 0; i < State->ResourceCount; i++) {
        if (State->Resources[i].ResourceId == ResourceId) {
            State->CacheHits++;
            *ResourceIndex = i;
            return STATUS_SUCCESS;
        }
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ResourceCount >= RH_MAX_RESOURCES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    resource = &State->Resources[State->ResourceCount];
    RtlZeroMemory(resource, sizeof(*resource));
    resource->ResourceId = ResourceId;
    resource->Kind = Kind;
    resource->PinCount = PinCount;
    resource->MaxClockHz = MaxClockHz;
    resource->DriveModes = DriveModes & 0x0F;           /* only modes 0..3 exist */
    resource->DataBitLengths = DataBitLengths;
    resource->Translated = TRUE;
    resource->Cached = TRUE;
    State->Translations++;
    *ResourceIndex = State->ResourceCount;
    State->ResourceCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    switch (Kind) {
    case RhKindGpio:
        (VOID)g_ValuePinCount;
        break;
    case RhKindSpi:
        (VOID)g_ValueMaxClock;
        (VOID)g_ValueDriveModes;
        (VOID)g_ValueDataBits;
        break;
    case RhKindI2c:
        (VOID)g_ValueMaxClock;      /* I2C has a clock and nothing else */
        break;
    case RhKindUnknown:
    default:
        break;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Query                                                             */
/* ------------------------------------------------------------------ */

/*
 * A GPIO consumer asks how many pins, an SPI consumer asks the clock and modes. Returning the wrong facet - clock for a GPIO
 * resource - would let a driver program hardware with a number that means nothing.
 */
static NTSTATUS
RhQueryPins(_Inout_ PRH_STATE State, _In_ ULONG ResourceIndex, _Out_ PULONG PinCount)
{
    if (ResourceIndex >= State->ResourceCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->Resources[ResourceIndex].Kind != RhKindGpio) {
        return STATUS_UNSUCCESSFUL;     /* not a GPIO resource */
    }
    *PinCount = State->Resources[ResourceIndex].PinCount;
    return STATUS_SUCCESS;
}

static NTSTATUS
RhQueryBus(_Inout_ PRH_STATE State, _In_ ULONG ResourceIndex, _Out_ PULONG MaxClockHz,
           _Out_ PULONG DriveModes, _Out_ PULONG DataBitLengths)
{
    if (ResourceIndex >= State->ResourceCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->Resources[ResourceIndex].Kind == RhKindGpio) {
        return STATUS_UNSUCCESSFUL;     /* a GPIO resource has no clock */
    }
    *MaxClockHz = State->Resources[ResourceIndex].MaxClockHz;
    *DriveModes = State->Resources[ResourceIndex].DriveModes;
    *DataBitLengths = State->Resources[ResourceIndex].DataBitLengths;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
RhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG resourceIndex = 0;
    ULONG pins = 0;
    ULONG clock = 0;
    ULONG modes = 0;
    ULONG bits = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rh, sizeof(g_Rh));
    KeInitializeSpinLock(&g_Rh.Lock);
    ExInitializeRundownProtection(&g_Rh.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rh.Self = deviceObject;

    (VOID)RhOpenHub(&g_Rh);

    /* An SPI descriptor with clock, modes and widths, then the same descriptor again: a cache hit. */
    (VOID)RhTranslate(&g_Rh, 0x00000000A1B2C3D4ULL, RhKindSpi, 0, 48000000, 0x0F, 0x07, &resourceIndex);
    (VOID)RhQueryBus(&g_Rh, resourceIndex, &clock, &modes, &bits);

    (VOID)RhTranslate(&g_Rh, 0x00000000A1B2C3D4ULL, RhKindSpi, 0, 48000000, 0x0F, 0x07, &resourceIndex);
    (VOID)RhTranslate(&g_Rh, 0x00000000B2C3D4E5ULL, RhKindGpio, 16, 0, 0, 0, &resourceIndex);
    (VOID)RhQueryPins(&g_Rh, resourceIndex, &pins);

    /* The KMDF registration and the RESOURCE_HUB interface are GAPs: wdf.h and the resource hub headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RhPassThrough;
    return STATUS_SUCCESS;
}
/*
 * bthleenum.c — Clean-room C reimplementation of Microsoft's
 *                 Microsoft.Bluetooth.Legacy.LEEnumerator.sys
 *                 ("Legacy Bluetooth LE Bus Enumerator", 156 KB, recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: KMDF with ksecdd imported, eighty Unicode strings and a hundred and sixteen ASCII symbols. The symbols name DeviceFdo, DevicePdo, ServicePdo, ServicePdoFileObject,
 *    FileRequestObject, FileRequestTimerObject, ServiceUuid and DIDVendorID/ProductID/Version. The Unicode strings carry BTHLE and a list of appearance categories:
 *    Communication.Phone, Computer, Display, Input.Remote, Multimedia.
 * 2. The mechanism falls out of those names: each GATT service, identified by ServiceUuid, is created as a PDO - a physical device object - so an ordinary driver can bind to a
 *    Bluetooth LE service exactly as it binds to hardware. Protocol-layer things become device-tree nodes, as swenum does for software devices.
 * 3. DIDVendorID, DIDProductID and DIDVersion mean it can also report the Device ID profile, so a driver can match on vendor and product like any other device.
 * 4. The appearance categories exist because the enumerator has to choose an icon and a default driver - this is a headset, this is a keyboard - and the Bluetooth appearance is a
 *    numeric enumeration rather than free text, which is why the names read as a list.
 * 5. ksecdd is imported because which services a client may read depends on the pairing: some GATT services require an encrypted link. BTHPORT owns pairing and encryption, and
 *    this driver decides what to expose once pairing is done.
 * 6. Enumeration now nests three deep: BTHPORT finds the device, bthenum gives it a relative identity, and this enumerates the services inside it - so a Bluetooth headset appears
 *    in Device Manager as an adapter, then a device, then a handful of children. The deepest layered enumeration in this project.
 * 7. The description says Legacy, which is worth noting: the mechanism is superseded but still present, and its name says so.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - GATT service discovery.
 *  - When PDOs are created and destroyed.
 *  - How the required security level is decided.
 *  - The complete appearance value table.
 *  - The bthenum interface.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define BL_POOL_TAG 0x656c7462u   /* 'btle' */
#define BL_MAX_SERVICES 8
#define BL_SECURITY_ENCRYPTED 2   /* some services only readable on an encrypted link */

/* Observed strings: the enumerator name and the appearance categories. */
static const WCHAR g_BthLe[] = L"BTHLE";
static const WCHAR g_AppearancePhone[] = L"Communication.Phone";
static const WCHAR g_AppearanceComputer[] = L"Computer";
static const WCHAR g_AppearanceDisplay[] = L"Display";
static const WCHAR g_AppearanceRemote[] = L"Input.Remote";
static const WCHAR g_AppearanceMultimedia[] = L"Multimedia";

/* The ASCII symbols, which name the device objects this driver creates. */
static const char g_SymDevicePdo[] = "DevicePdo";
static const char g_SymServicePdo[] = "ServicePdo";
static const char g_SymServicePdoFo[] = "ServicePdoFileObject";
static const char g_SymRequestTimer[] = "FileRequestTimerObject";
static const char g_SymPdoResult[] = "BthLEServicePdoCreationResult";

/* Which appearance class a service tree belongs to, which decides icon and default driver. */
typedef enum _BL_APPEARANCE {
    BlAppearanceUnknown = 0,
    BlAppearancePhone,
    BlAppearanceComputer,
    BlAppearanceDisplay,
    BlAppearanceRemote,
    BlAppearanceMultimedia
} BL_APPEARANCE;

/* One GATT service, promoted to a device node of its own. */
typedef struct _BL_SERVICE {
    ULONG           ServiceId;
    ULONG           ServiceUuid;        /* the identity a driver binds to */
    ULONG           VendorId;           /* from the Device ID profile */
    ULONG           ProductId;
    ULONG           Version;
    ULONG           RequiredSecurity;   /* some services need an encrypted link */
    ULONG           Opens;
    BOOLEAN         PdoCreated;
    BOOLEAN         Exposed;
} BL_SERVICE, *PBL_SERVICE;

typedef struct _BL_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BL_SERVICE      Services[BL_MAX_SERVICES];
    ULONG           ServiceCount;
    BL_APPEARANCE   Appearance;
    ULONG           PdosCreated;
    ULONG           PdosRefused;        /* security too weak to expose */
    ULONG           Requests;
    ULONG           RequestTimeouts;
    BOOLEAN         DevicePaired;
    EX_RUNDOWN_REF  Rundown;
} BL_STATE, *PBL_STATE;

static BL_STATE g_Bl;

/* ------------------------------------------------------------------ */
/* Services                                                          */
/* ------------------------------------------------------------------ */

/*
 * Each service becomes a PDO so that an ordinary driver can bind to it without knowing anything about Bluetooth. The price is a longer device tree: a headset with five services
 * produces five children.
 * GAP: GATT service discovery and the timing of PDO creation.
 */
static NTSTATUS
BlAddService(_Inout_ PBL_STATE State, _In_ ULONG ServiceUuid, _In_ ULONG RequiredSecurity,
             _Out_ PULONG ServiceId)
{
    KIRQL irql;
    PBL_SERVICE svc;

    if (ServiceUuid == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ServiceCount >= BL_MAX_SERVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    svc = &State->Services[State->ServiceCount++];
    RtlZeroMemory(svc, sizeof(*svc));
    svc->ServiceId = State->ServiceCount;
    svc->ServiceUuid = ServiceUuid;
    svc->RequiredSecurity = RequiredSecurity;
    *ServiceId = svc->ServiceId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_BthLe;
    (VOID)g_SymDevicePdo;
    return STATUS_SUCCESS;
}

/*
 * Exposing a service requires the pairing to be good enough for its security requirement: a service that demands an encrypted link must not be visible on a plaintext one, or the
 * driver above would be handed a handle it cannot use.
 */
static NTSTATUS
BlCreateServicePdo(_Inout_ PBL_STATE State, _In_ ULONG ServiceId, _In_ ULONG CurrentSecurity,
                   _Out_ PBOOLEAN Created)
{
    ULONG i;

    *Created = FALSE;

    for (i = 0; i < State->ServiceCount; i++) {
        PBL_SERVICE svc = &State->Services[i];

        if (svc->ServiceId != ServiceId) {
            continue;
        }
        if (!State->DevicePaired) {
            /* Nothing is exposed before pairing. */
            State->PdosRefused++;
            (VOID)g_SymPdoResult;
            return STATUS_UNSUCCESSFUL;
        }
        if (CurrentSecurity < svc->RequiredSecurity) {
            /* The link is not protected enough for this service. */
            State->PdosRefused++;
            (VOID)g_SymPdoResult;
            return STATUS_ACCESS_DENIED;
        }
        if (svc->PdoCreated) {
            return STATUS_UNSUCCESSFUL;     /* one PDO per service */
        }
        svc->PdoCreated = TRUE;
        svc->Exposed = TRUE;
        State->PdosCreated++;
        *Created = TRUE;
        (VOID)g_SymServicePdo;
        (VOID)g_SymServicePdoFo;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * The Device ID profile lets a driver match on vendor and product like any other device, which is what makes a GATT service bindable by ordinary Plug and Play rules.
 */
static NTSTATUS
BlSetDeviceId(_Inout_ PBL_STATE State, _In_ ULONG ServiceId, _In_ ULONG VendorId,
              _In_ ULONG ProductId, _In_ ULONG Version)
{
    ULONG i;

    for (i = 0; i < State->ServiceCount; i++) {
        PBL_SERVICE svc = &State->Services[i];

        if (svc->ServiceId != ServiceId) {
            continue;
        }
        if (svc->Exposed) {
            /* Cannot change identity after a driver may already have bound. */
            return STATUS_UNSUCCESSFUL;
        }
        svc->VendorId = VendorId;
        svc->ProductId = ProductId;
        svc->Version = Version;
        (VOID)g_SymServicePdo;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Appearance                                                        */
/* ------------------------------------------------------------------ */

/*
 * The appearance is a numeric enumeration in the Bluetooth specification, which is why the names read as a list. It decides the icon and the default driver.
 */
static NTSTATUS
BlSetAppearance(_Inout_ PBL_STATE State, _In_ BL_APPEARANCE Appearance)
{
    if (Appearance > BlAppearanceMultimedia) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Appearance = Appearance;
    switch (Appearance) {
    case BlAppearancePhone:      (VOID)g_AppearancePhone; break;
    case BlAppearanceComputer:   (VOID)g_AppearanceComputer; break;
    case BlAppearanceDisplay:    (VOID)g_AppearanceDisplay; break;
    case BlAppearanceRemote:     (VOID)g_AppearanceRemote; break;
    case BlAppearanceMultimedia: (VOID)g_AppearanceMultimedia; break;
    default: break;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Requests                                                          */
/* ------------------------------------------------------------------ */

/*
 * Each exposed PDO has a file object and a request timer, because a service may take its time to answer and the caller must not wait indefinitely.
 */
static NTSTATUS
BlHandleRequest(_Inout_ PBL_STATE State, _In_ ULONG ServiceId, _In_ BOOLEAN AnsweredInTime)
{
    ULONG i;

    for (i = 0; i < State->ServiceCount; i++) {
        PBL_SERVICE svc = &State->Services[i];

        if (svc->ServiceId != ServiceId) {
            continue;
        }
        if (!svc->Exposed) {
            return STATUS_UNSUCCESSFUL;     /* no PDO, so no handle to serve */
        }
        State->Requests++;
        svc->Opens++;
        if (!AnsweredInTime) {
            State->RequestTimeouts++;
            (VOID)g_SymRequestTimer;
            return STATUS_UNSUCCESSFUL;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
BlSetPaired(_Inout_ PBL_STATE State, _In_ BOOLEAN Paired)
{
    State->DevicePaired = Paired;
    if (!Paired) {
        /* Unpairing withdraws every exposed service: the security basis is gone. */
        for (ULONG i = 0; i < State->ServiceCount; i++) {
            State->Services[i].Exposed = FALSE;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */
static NTSTATUS NTAPI
BlPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG svcA = 0;
    ULONG svcB = 0;
    BOOLEAN created = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bl, sizeof(g_Bl));
    KeInitializeSpinLock(&g_Bl.Lock);
    ExInitializeRundownProtection(&g_Bl.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bl.Self = deviceObject;

    /* Two services - one plaintext, one requiring an encrypted link - then exposure refused before pairing, granted after it, and the weaker service rejected on a weak link. */
    (VOID)BlSetAppearance(&g_Bl, BlAppearanceRemote);
    (VOID)BlAddService(&g_Bl, 0x180D /* heart rate */, 0, &svcA);
    (VOID)BlAddService(&g_Bl, 0x1812 /* HID over GATT */, BL_SECURITY_ENCRYPTED, &svcB);
    (VOID)BlCreateServicePdo(&g_Bl, svcA, 0, &created);          /* refused: not paired */
    BlSetPaired(&g_Bl, TRUE);
    (VOID)BlSetDeviceId(&g_Bl, svcA, 0x0006, 0x0001, 0x0100);
    (VOID)BlCreateServicePdo(&g_Bl, svcA, 0, &created);          /* created: no security needed */
    (VOID)BlCreateServicePdo(&g_Bl, svcB, 1, &created);          /* refused: link not encrypted */
    (VOID)BlHandleRequest(&g_Bl, svcA, TRUE);

    /* GATT discovery, PDO timing, the security decision and the appearance table are GAPs: the Bluetooth specification is public but the Windows enumerator interface is not, so
     * they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BlPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BlPassThrough;
    return STATUS_SUCCESS;
}

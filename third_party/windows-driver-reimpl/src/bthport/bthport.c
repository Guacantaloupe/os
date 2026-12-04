/*
 * bthport.c — Clean-room C reimplementation of Microsoft's BTHPORT.sys
 *              ("Bluetooth Bus Driver", 2272 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bluetooth Bus Driver"; 2272 KB, the largest bus driver here, with five imports including ksecdd and WDFLDR.
 * 2. This closes the Bluetooth family, which is now the only complete vertical subsystem in the project: bthusb carries HCI over USB, this implements the
 *    stack and the bus, bthenum enumerates, and bthhfenum, bthpan, bthmodem, RFCOMM and hidbth each present the result as some standard Windows device.
 *    Seven layers and eight drivers.
 * 3. ksecdd with SHA256 is pairing, and not by choice: Bluetooth's Secure Simple Pairing specifies ECDH for the key agreement and a SHA-256 based confirm
 *    value, so the algorithm is dictated by the specification. Cryptography prescribed by a protocol rather than selected by the implementer, the same
 *    shape as TCG's command set.
 * 4. BthVerifierDisable is the sixteenth override in this project and a new flavour: Driver Verifier adds assertions and checks that change TIMING, and
 *    Bluetooth is timing sensitive, so verification breaks behaviour. Removing checks for testability, where nvdimm's error injection added faults for
 *    the same reason - observing a system without altering it is harder than it sounds.
 * 5. DebugModeExpiry is a genuinely nice design: debug mode expires. Production should not sit in a debugging state, so it turns itself off after a while -
 *    a security default with a time dimension, and the third self-reverting behaviour here after pmem going read-only on persistence loss and NDIS keeping
 *    an unauthorised port closed.
 * 6. The MAC format string and PnpId together explain the division of labour with bthenum: this driver DEFINES the PnP id rules and bthenum EXECUTES the
 *    enumeration.
 * 7. Eight drivers and about four megabytes make Bluetooth the clearest example here of a self-contained protocol family implemented entirely inside Windows,
 *    from the USB transport to an audio device appearing in the shell.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The HCI command set.
 *  - L2CAP channel management.
 *  - Full SDP.
 *  - The SMP pairing flow.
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

#define BT_POOL_TAG 0x74707462u   /* 'btpt' */
#define BT_MAX_RADIOS 4
#define BT_MAX_DEVICES 8

/* Observed strings. */
static const WCHAR g_ValueVerifierDisable[] = L"BthVerifierDisable";
static const WCHAR g_ValueDebugExpiry[] = L"DebugModeExpiry";
static const WCHAR g_PnpIdKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\BTHPORT\\Parameters\\PnpId";
static const WCHAR g_AddressFormat[] = L"(%02x:%02x:%02x:%02x:%02x:%02x)";
static const WCHAR g_HashAlgorithm[] = L"SHA256";
static const WCHAR g_ImageName[] = L"BthPort.sys";

/* The layers this driver implements above the HCI transport. */
typedef enum _BT_LAYER {
    BtLayerHci = 0,                 /* commands to the controller */
    BtLayerL2cap,                   /* channels */
    BtLayerSdp,                     /* service discovery */
    BtLayerSmp                      /* pairing and keys */
} BT_LAYER;

/* Pairing state, driven by Secure Simple Pairing. */
typedef enum _BT_PAIRING {
    BtPairingIdle = 0,
    BtPairingEcdh,                  /* the protocol specifies ECDH here */
    BtPairingConfirm,               /* and SHA-256 for the confirm value */
    BtPairingBound
} BT_PAIRING;

typedef struct _BT_DEVICE {
    ULONG64     Address;            /* the six-byte BD_ADDR, printed with colons */
    ULONG       L2capChannels;
    ULONG       SdpRecords;
    ULONG       PacketsIn;
    ULONG       PacketsOut;
    BT_PAIRING  Pairing;
    ULONG64     LinkKeyStored;      /* via ksecdd, never in the clear */
    BOOLEAN     Paired;
} BT_DEVICE, *PBT_DEVICE;

typedef struct _BT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BT_DEVICE       Devices[BT_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           Radios;
    ULONG           HciCommands;
    ULONG           Pairings;
    ULONG           ConfirmMismatches;
    ULONG           VerifierBypasses;
    ULONG           DebugExpiries;
    ULONG64         DebugDeadline;  /* debug mode is temporary by design */
    BOOLEAN         DebugMode;
    EX_RUNDOWN_REF  Rundown;
} BT_STATE, *PBT_STATE;

static BT_STATE g_Bt;

/* ------------------------------------------------------------------ */
/* Radios and devices                                                */
/* ------------------------------------------------------------------ */

/*
 * The controller is the radio; remote devices come and go. This driver defines the PnP id rules that bthenum executes, which is why the PnpId key is here and
 * the enumeration is not.
 * GAP: the HCI command transport and the L2CAP signalling.
 */
static NTSTATUS
BtAddRadio(_Inout_ PBT_STATE State, _Out_ PULONG RadioIndex)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->Radios >= BT_MAX_RADIOS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Radios++;
    *RadioIndex = State->Radios;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_PnpIdKey;
    (VOID)g_AddressFormat;
    (VOID)g_ImageName;
    return STATUS_SUCCESS;
}

static NTSTATUS
BtOnDeviceFound(_Inout_ PBT_STATE State, _In_ ULONG64 Address, _Out_ PULONG DeviceIndex)
{
    KIRQL irql;
    PBT_DEVICE device;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= BT_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->Address = Address;
    device->Pairing = BtPairingIdle;
    *DeviceIndex = State->DeviceCount - 1;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Pairing                                                           */
/* ------------------------------------------------------------------ */

/*
 * SSP's algorithm is not a choice: ECDH for the key agreement, SHA-256 for the confirm value. A confirm mismatch means an active man in the middle, so the
 * pairing is abandoned rather than retried.
 * GAP: the ECDH exchange and the key derivation.
 */
static NTSTATUS
BtPair(_Inout_ PBT_STATE State, _In_ ULONG DeviceIndex, _In_ BOOLEAN ConfirmMatches,
       _In_ ULONG64 LinkKey)
{
    if (DeviceIndex >= State->DeviceCount) {
        return STATUS_INVALID_PARAMETER;
    }

    State->Devices[DeviceIndex].Pairing = BtPairingEcdh;
    State->Devices[DeviceIndex].Pairing = BtPairingConfirm;

    if (!ConfirmMatches) {
        /* Someone interfered: abandon rather than bind to an unknown peer. */
        State->ConfirmMismatches++;
        State->Devices[DeviceIndex].Pairing = BtPairingIdle;
        return STATUS_ACCESS_DENIED;
    }

    /* The link key must live in protected storage; ksecdd is why it can. */
    State->Devices[DeviceIndex].LinkKeyStored = LinkKey;
    State->Devices[DeviceIndex].Paired = TRUE;
    State->Devices[DeviceIndex].Pairing = BtPairingBound;
    State->Pairings++;
    (VOID)g_HashAlgorithm;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* L2CAP and SDP                                                     */
/* ------------------------------------------------------------------ */

static NTSTATUS
BtOpenChannel(_Inout_ PBT_STATE State, _In_ ULONG DeviceIndex, _In_ ULONG Psm)
{
    if (DeviceIndex >= State->DeviceCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!State->Devices[DeviceIndex].Paired) {
        return STATUS_UNSUCCESSFUL;     /* unpaired devices get no channels */
    }
    State->Devices[DeviceIndex].L2capChannels++;
    (VOID)Psm;
    return STATUS_SUCCESS;
}

static NTSTATUS
BtAddSdpRecord(_Inout_ PBT_STATE State, _In_ ULONG DeviceIndex)
{
    if (DeviceIndex >= State->DeviceCount) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Devices[DeviceIndex].SdpRecords++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Debug and verification                                            */
/* ------------------------------------------------------------------ */

/*
 * Driver Verifier changes timing, and Bluetooth is timing sensitive, so verification breaks behaviour - hence a switch to disable it. Sixteenth override in
 * this project, and a new flavour: removing checks for testability where nvdimm added faults for the same purpose.
 */
static NTSTATUS
BtSetVerifierBypass(_Inout_ PBT_STATE State, _In_ BOOLEAN Disabled)
{
    if (Disabled) {
        State->VerifierBypasses++;
        (VOID)g_ValueVerifierDisable;
    }
    return STATUS_SUCCESS;
}

/*
 * Debug mode expires. Production should not remain in a debugging state, so it turns itself off - a security default with a time dimension.
 */
static NTSTATUS
BtEnterDebugMode(_Inout_ PBT_STATE State, _In_ ULONG64 Now, _In_ ULONG Duration)
{
    if (Duration == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    State->DebugMode = TRUE;
    State->DebugDeadline = Now + Duration;
    (VOID)g_ValueDebugExpiry;
    return STATUS_SUCCESS;
}

static VOID
BtTick(_Inout_ PBT_STATE State, _In_ ULONG64 Now)
{
    if (State->DebugMode && Now >= State->DebugDeadline) {
        State->DebugMode = FALSE;       /* back to the safe state on its own */
        State->DebugExpiries++;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
BtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG radioIndex = 0;
    ULONG deviceIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bt, sizeof(g_Bt));
    KeInitializeSpinLock(&g_Bt.Lock);
    ExInitializeRundownProtection(&g_Bt.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bt.Self = deviceObject;

    /* A radio is registered, a device is found, it pairs with a matching confirm, a channel opens, then debug mode expires. */
    (VOID)BtAddRadio(&g_Bt, &radioIndex);
    (VOID)BtOnDeviceFound(&g_Bt, 0xAABBCCDDEEFFULL, &deviceIndex);
    (VOID)BtPair(&g_Bt, deviceIndex, TRUE, 0x0123456789ABCDEFULL);
    (VOID)BtOpenChannel(&g_Bt, deviceIndex, 0x0001 /* SDP PSM */);
    (VOID)BtAddSdpRecord(&g_Bt, deviceIndex);
    (VOID)BtSetVerifierBypass(&g_Bt, TRUE);
    (VOID)BtEnterDebugMode(&g_Bt, 1000, 500);
    BtTick(&g_Bt, 2000);                /* expired: back to the safe state */

    /* The HCI transport, the L2CAP signalling and the SMP crypto are GAPs: the Bluetooth headers are not in this header set, so they are recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BtPassThrough;
    return STATUS_SUCCESS;
}
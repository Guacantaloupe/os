/*
 * bthenum.c — Clean-room C reimplementation of Microsoft's bthenum.sys
 *              ("Bluetooth Bus Extender", 144 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bluetooth Bus Extender"; two DLLs - ntoskrnl and WppRecorder. The string table is rich in device naming, plus
 *    _HCIBYPASS, BTHENUM\GENERIC_DEVICE and Computer.Desktop/Laptop/Server.
 * 2. This is the hub of the Bluetooth family in this project: bthusb for the USB adapter, this one enumerating remote devices, then bthhfenum
 *    for headsets, bthpan for networking, bthmodem and RFCOMM for serial, hidbth for input, all above bthmini. Its job is the definition of a
 *    bus - turn discovered devices into PnP nodes - so it joins the seven enumerators already here.
 * 3. The address formats are the most elaborate naming in the project: Bluetooth#Bluetooth<local>-<remote>, and for RFCOMM services an
 *    additional #RFCOMM:channel:{GUID}. Two addresses are needed because a Bluetooth identity is RELATIVE - the same headset means different
 *    things to two different adapters, and its pairing keys belong to the adapter it paired with. Compare PCI and USB, which identify a device
 *    by topological position, and VMBus by interface GUID. Four identity models, and Bluetooth's is the only relative one, because there is no
 *    physical connection to point at; pairing is the relationship that names the device.
 * 4. GENERIC_DEVICE is the fallback for a device with no matching profile driver, so it still appears in Device Manager rather than as an unknown
 *    device - the second deliberate catch-all in this project after swenum.
 * 5. _HCIBYPASS lets an application talk to the controller directly, skipping the Bluetooth stack, which newer LE features such as direction
 *    finding need before the standard command set covers them. The cost is that bypassing the stack bypasses its checks - the fourteenth
 *    override here, and of the same character as IgnorePartitionPrivileges: architecture given up for capability.
 * 6. Computer.Desktop, Laptop and Server are classes of device under the major class "computer" in the 24-bit Class of Device. When a remote
 *    device is discovered, its class is the only hint about which profiles it might want - a laptop suggests dial-up, a headset suggests audio, a
 *    keyboard suggests HID. A self-declared type deciding who drives it, exactly as HDAudBus's FUNC_xx does for audio codecs.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Full SDP parsing.
 *  - The device class table.
 *  - The bthport interface.
 *  - HCIBYPASS implementation.
 *  - The pairing flow.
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

#define BE_POOL_TAG 0x656e7462u   /* 'btne' */
#define BE_MAX_DEVICES 8

/* Observed strings. */
static const WCHAR g_HardwareId[] = L"BTHENUM\\Dev_%04X%08X";
static const WCHAR g_GenericId[] = L"BTHENUM\\GENERIC_DEVICE";
static const WCHAR g_InstanceFormat[] =
    L"Bluetooth#Bluetooth%02.2x:%02.2x:%02.2x:%02.2x:%02.2x:%02.2x-%02.2x:%02.2x:%02.2x:%02.2x:%02.2x:%02.2x";
static const WCHAR g_RfcommInstanceFormat[] =
    L"Bluetooth#Bluetooth%02.2x:%02.2x:%02.2x:%02.2x:%02.2x:%02.2x-%02.2x:%02.2x:%02.2x:%02.2x:%02.2x:%02.2x#RFCOMM:%08.8lx:{%08.8lx-%04.4hx-%04.4hx-%02.2hhx%02.2hhx-%02.2hhx%02.2hhx%02.2hhx%02.2hhx%02.2hhx%02.2hhx}";
static const WCHAR g_AddressFormat[] = L"%02.2x:%02.2x:%02.2x:%02.2x:%02.2x:%02.2x";
static const WCHAR g_ValueHciBypass[] = L"_HCIBYPASS";
static const WCHAR g_LocalMfg[] = L"_LOCALMFG&";
static const WCHAR g_Generic[] = L"_GENERIC";
static const WCHAR g_ClassDesktop[] = L"Computer.Desktop";
static const WCHAR g_ClassLaptop[] = L"Computer.Laptop";
static const WCHAR g_ClassServer[] = L"Computer.Server";
static const WCHAR g_Unknown[] = L"Unknown";

/* What the device's class of device suggests it wants. */
typedef enum _BE_PROFILE_HINT {
    BeHintUnknown = 0,
    BeHintSerial,                   /* a computer class suggests dial-up or serial */
    BeHintAudio,                    /* a headset suggests HFP or A2DP */
    BeHintHid,                      /* a keyboard or mouse suggests HID */
    BeHintNetwork                   /* a NAP suggests PAN */
} BE_PROFILE_HINT;

typedef struct _BE_DEVICE {
    ULONG           DeviceIndex;
    ULONG64         LocalRadio;     /* identity is relative to THIS adapter */
    ULONG64         RemoteDevice;
    ULONG           ClassOfDevice;  /* 24 bits: major, minor and service classes */
    BE_PROFILE_HINT Hint;
    ULONG           RfcommChannel;
    BOOLEAN         Paired;
    BOOLEAN         GenericFallback;    /* no matching profile driver */
} BE_DEVICE, *PBE_DEVICE;

typedef struct _BE_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BE_DEVICE       Devices[BE_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           Enumerations;
    ULONG           GenericFallbacks;
    ULONG           HciBypassSessions;
    ULONG           ClassHintsApplied;
    EX_RUNDOWN_REF  Rundown;
} BE_STATE, *PBE_STATE;

static BE_STATE g_Be;

/* ------------------------------------------------------------------ */
/* Class of device                                                   */
/* ------------------------------------------------------------------ */

/*
 * The class of device is the only hint available about what a discovered device wants, so it decides which profile drivers get a chance. Desktop,
 * laptop and server are subdivisions of the major class "computer".
 */
static BE_PROFILE_HINT
BeHintFromClass(_Inout_ PBE_STATE State, _In_ ULONG ClassOfDevice)
{
    ULONG major = (ClassOfDevice >> 8) & 0x1F;

    State->ClassHintsApplied++;

    /* Major class values come from the Bluetooth assigned numbers. */
    switch (major) {
    case 0x01:                          /* computer */
        (VOID)g_ClassDesktop;
        (VOID)g_ClassLaptop;
        (VOID)g_ClassServer;
        State->ClassHintsApplied++;
        return BeHintSerial;
    case 0x04:                          /* audio/video */
        return BeHintAudio;
    case 0x05:                          /* peripheral */
        return BeHintHid;
    case 0x00:                          /* miscellaneous: often a NAP */
        return BeHintNetwork;
    default:
        (VOID)g_Unknown;
        return BeHintUnknown;
    }
}

/* ------------------------------------------------------------------ */
/* Enumeration                                                       */
/* ------------------------------------------------------------------ */

/*
 * Discovery produces a device whose instance id names BOTH radios, because the same headset is a different device to each adapter - pairing keys
 * belong to the pair, not to the headset alone.
 * GAP: the SDP query and the PDO creation.
 */
static NTSTATUS
BeAddDevice(_Inout_ PBE_STATE State, _In_ ULONG64 LocalRadio, _In_ ULONG64 RemoteDevice,
            _In_ ULONG ClassOfDevice, _In_ BOOLEAN Paired, _Out_ PULONG DeviceIndex)
{
    KIRQL irql;
    PBE_DEVICE device;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= BE_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceIndex = State->DeviceCount;
    device->LocalRadio = LocalRadio;
    device->RemoteDevice = RemoteDevice;
    device->ClassOfDevice = ClassOfDevice;
    device->Paired = Paired;
    device->Hint = BeHintFromClass(State, ClassOfDevice);
    State->Enumerations++;
    KeReleaseSpinLock(&State->Lock, irql);

    *DeviceIndex = device->DeviceIndex;

    for (i = 0; i < 1; i++) {
        (VOID)g_HardwareId;
        (VOID)g_InstanceFormat;
        (VOID)g_RfcommInstanceFormat;
        (VOID)g_AddressFormat;
        (VOID)g_LocalMfg;
        (VOID)g_Generic;
    }
    return STATUS_SUCCESS;
}

/*
 * A device with no matching profile driver is still enumerated, under the generic id, so that it shows up as a device rather than an unknown one.
 */
static NTSTATUS
BePublishGeneric(_Inout_ PBE_STATE State, _In_ ULONG DeviceIndex)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceIndex != DeviceIndex) {
            continue;
        }
        State->Devices[i].GenericFallback = TRUE;
        State->GenericFallbacks++;
        (VOID)g_GenericId;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* RFCOMM services                                                   */
/* ------------------------------------------------------------------ */

/*
 * An RFCOMM service instance carries the channel number and the service class GUID in its instance id, because on one paired device several
 * services may exist and only the pair (channel, GUID) identifies which.
 */
static NTSTATUS
BeBindRfcommService(_Inout_ PBE_STATE State, _In_ ULONG DeviceIndex, _In_ ULONG Channel)
{
    ULONG i;

    if (Channel == 0 || Channel > 30) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceIndex != DeviceIndex) {
            continue;
        }
        if (!State->Devices[i].Paired) {
            return STATUS_UNSUCCESSFUL;     /* services on an unpaired device are not exposed */
        }
        State->Devices[i].RfcommChannel = Channel;
        State->Devices[i].Hint = BeHintSerial;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* HCI bypass                                                        */
/* ------------------------------------------------------------------ */

/*
 * Bypassing the stack gives an application raw HCI for features the standard commands do not cover yet - and skips every check the stack would
 * have applied. Capability bought with architectural constraint.
 */
static NTSTATUS
BeOpenHciBypass(_Inout_ PBE_STATE State, _In_ BOOLEAN StackChecksRequired)
{
    if (StackChecksRequired) {
        /* The caller asked for checks that the bypass by definition does not perform. */
        return STATUS_UNSUCCESSFUL;
    }
    State->HciBypassSessions++;
    (VOID)g_ValueHciBypass;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BePassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG deviceIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Be, sizeof(g_Be));
    KeInitializeSpinLock(&g_Be.Lock);
    ExInitializeRundownProtection(&g_Be.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Be.Self = deviceObject;

    /* A paired headset is discovered (audio class), its RFCOMM channel binds, and a generic fallback is published. */
    (VOID)BeAddDevice(&g_Be, 0x001122334455ULL, 0xAABBCCDDEEFFULL,
                      0x240404 /* audio, headset */, TRUE, &deviceIndex);
    (VOID)BeBindRfcommService(&g_Be, deviceIndex, 3);
    (VOID)BePublishGeneric(&g_Be, deviceIndex);
    (VOID)BeOpenHciBypass(&g_Be, FALSE);

    /* The SDP query, the PDO creation and the bthport interface are GAPs: the Bluetooth headers are not in this header set, so they are recorded
     * rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BePassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BePassThrough;
    return STATUS_SUCCESS;
}
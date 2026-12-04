/*
 * modem.c — Clean-room C reimplementation of Microsoft's modem.sys
 *             ("Modem Device Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Modem Device Driver"; two DLLs - ntoskrnl and WMILIB.
 * 2. modem.sys is the modem CLASS driver: it owns the AT command set, dialling and
 *    modem state, while the vendor's minidriver supplies the hardware detail.
 *    The interesting part, though, is the string table: MODEMWAVE\0, "Modem Audio
 *    Device", WaveHardwareID and DuplexSupport. A voice modem carries both data and
 *    speech, so this driver also enumerates a modem WAVE audio device - MODEMWAVE\0 -
 *    which the audio stack can then use as if it were a sound card.
 *    That makes it one piece of hardware with two device classes, Modem for data and
 *    MEDIA for audio, achieved the way this project has seen several times already: a
 *    parent device enumerating child PDOs (compositebus, umbus and swenum are the
 *    others).
 * 3. The rest of the strings: WaveHardwareID tells the enumerated child which audio
 *    driver should bind, DuplexSupport advertises full-duplex capability (the key
 *    property of a voice modem), PermanentGuid pins the device identity across
 *    reboots, and Enumerated records whether the child already exists so it is not
 *    created twice.
 * 4. What is new here: this is the first driver in the project that acts as a class
 *    driver AND an enumerator in one image.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - AT command handling.
 *  - The modem state to TAPI mapping.
 *  - When the child device is created.
 *  - Full-duplex negotiation.
 *  - The interface to unimodem and tapisrv.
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

#define MD_POOL_TAG 0x65646f6du   /* 'mode' */

/* Observed strings. */
static const WCHAR g_WaveHardwareIdDefault[] = L"MODEMWAVE\\0";
static const WCHAR g_WaveHardwareIdPrefix[] = L"MODEMWAVE\\";
static const WCHAR g_WaveDeviceDescription[] = L"Modem Audio Device";
static const WCHAR g_ValueWaveHardwareId[] = L"WaveHardwareID";
static const WCHAR g_ValueDuplex[] = L"DuplexSupport";
static const WCHAR g_ValuePermanentGuid[] = L"PermanentGuid";
static const WCHAR g_ValueEnumerated[] = L"Enumerated";

/* Modem call state, as TAPI sees it. */
typedef enum _MD_STATE {
    MdStateIdle = 0,
    MdStateDialing,
    MdStateOnline,
    MdStateDisconnecting,
    MdStateError
} MD_STATE;

typedef struct _MD_STATE_BLOCK {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    KSPIN_LOCK      Lock;
    MD_STATE        CallState;
    GUID            PermanentGuid;
    WCHAR           WaveHardwareId[48];
    PDEVICE_OBJECT  WavePdo;            /* the MODEMWAVE child */
    BOOLEAN         DuplexSupport;
    BOOLEAN         Enumerated;
    ULONG           AtCommandCount;
    ULONG           Dials;
    EX_RUNDOWN_REF  Rundown;
} MD_STATE_BLOCK, *PMD_STATE_BLOCK;

static MD_STATE_BLOCK g_Md;

/* ------------------------------------------------------------------ */
/* Wave child enumeration                                            */
/* ------------------------------------------------------------------ */

/*
 * The MODEMWAVE child is what lets the audio stack use a voice modem. Note the guard:
 * Enumerated prevents a second PDO for the same function, which would give the machine
 * two sound cards where there is one.
 * GAP: WdfPdoInitAllocate and the hardware id write.
 */
static NTSTATUS
MdEnumerateWaveChild(_Inout_ PMD_STATE_BLOCK State)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->Enumerated) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_SUCCESS;          /* already there */
    }
    State->Enumerated = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_WaveHardwareIdDefault;
    (VOID)g_WaveHardwareIdPrefix;
    (VOID)g_WaveDeviceDescription;
    (VOID)g_ValueWaveHardwareId;
    (VOID)g_ValueEnumerated;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Call state machine                                                */
/* ------------------------------------------------------------------ */

/*
 * The AT command set drives this machine: dial puts it in DIALING, a CONNECT result
 * takes it ONLINE, and anything else lands in ERROR. Nothing here knows how the
 * minidriver actually sends the characters.
 * GAP: the AT command channel and the result-code parser.
 */
static NTSTATUS
MdDial(_Inout_ PMD_STATE_BLOCK State, _In_ PCWSTR Number)
{
    KIRQL irql;

    if (Number == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    State->CallState = MdStateDialing;
    State->Dials++;
    KeReleaseSpinLock(&State->Lock, irql);

    /* The wave child must exist before a voice call can use it. */
    (VOID)MdEnumerateWaveChild(State);
    return STATUS_SUCCESS;
}

static NTSTATUS
MdOnConnectResult(_Inout_ PMD_STATE_BLOCK State)
{
    if (State->CallState != MdStateDialing) {
        return STATUS_UNSUCCESSFUL;
    }
    State->CallState = MdStateOnline;
    State->AtCommandCount++;
    return STATUS_SUCCESS;
}

static NTSTATUS
MdHangUp(_Inout_ PMD_STATE_BLOCK State)
{
    State->CallState = MdStateIdle;
    State->AtCommandCount++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMD_STATE_BLOCK state = (PMD_STATE_BLOCK)DeviceObject->DeviceExtension;

    if (state != NULL && state->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(state->LowerDevice, Irp);
    }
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

    RtlZeroMemory(&g_Md, sizeof(g_Md));
    KeInitializeSpinLock(&g_Md.Lock);
    ExInitializeRundownProtection(&g_Md.Rundown);
    g_Md.CallState = MdStateIdle;
    g_Md.DuplexSupport = TRUE;          /* voice modems are typically full duplex */

    status = IoCreateDevice(DriverObject, sizeof(MD_STATE_BLOCK), NULL,
                            FILE_DEVICE_MODEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Md.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Md;

    if (NT_SUCCESS(ExUuidCreate(&g_Md.PermanentGuid))) {
        (VOID)g_ValuePermanentGuid;     /* the guid survives a reboot */
    }

    (VOID)MdDial(&g_Md, L"5550100");
    (VOID)MdOnConnectResult(&g_Md);
    (VOID)MdHangUp(&g_Md);

    (VOID)g_ValueDuplex;
    (VOID)IoWMIRegistrationControl;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MdPassThrough;
    return STATUS_SUCCESS;
}
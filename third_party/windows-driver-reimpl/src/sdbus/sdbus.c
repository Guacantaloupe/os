/*
 * sdbus.c — Clean-room C reimplementation of Microsoft's sdbus.sys
 *            ("SecureDigital Bus Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "SecureDigital Bus Driver"; two DLLs - ntoskrnl and HAL.
 * 2. This sits one level below sdstor (last round). sdstor is the STORAGE class driver and only
 *    understands memory cards; sdbus is the BUS driver and enumerates every kind of card that can
 *    go into an SD slot - memory cards (SDSC, SDHC, SDXC), SDIO cards (Wi-Fi, Bluetooth, GPS) and
 *    combo cards - creating a PDO for each and letting the right driver bind.
 * 3. MemCardInitTimeout and IoCardInitTimeout being separate is the direct evidence for that split.
 *    An SDIO card has to load firmware and may take hundreds of milliseconds, while a memory card
 *    initialises in tens. One shared timeout would either fail every SDIO card or make a broken
 *    memory card hang for too long.
 * 4. Two more strings describe SD's practical problems: PollTimerInterval exists because SD has no
 *    standard insertion mechanism the way USB has electrical detection - host controllers usually
 *    have a card-detect pin, but some platforms poll instead. NonremovableDevice covers cards
 *    soldered to the board, which must not be offered as removable or the user could be invited to
 *    "safely remove" a system disk.
 * 5. RESOURCE_HUB appears a fifth time: the card-detect and power-control pins are ACPI-declared
 *    GPIOs, so the bus driver reaches the hub as well.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The card type identification sequence.
 *  - SDIO enumeration detail.
 *  - Switching between polling and interrupt detection.
 *  - Power sequencing.
 *  - The interface to the host controller.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef STATUS_NO_MEDIA_IN_DEVICE
#define STATUS_NO_MEDIA_IN_DEVICE ((NTSTATUS)0xC0000013L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define SB_POOL_TAG 0x73756264u   /* 'dbus' */
#define SB_MAX_SLOTS 4

/* Observed strings. */
static const WCHAR g_ResourceHub[] = L"\\Device\\RESOURCE_HUB\\";
static const WCHAR g_ValueNonremovable[] = L"NonremovableDevice";
static const WCHAR g_ValuePollInterval[] = L"PollTimerInterval";
static const WCHAR g_ValueMemCardTimeout[] = L"MemCardInitTimeout";
static const WCHAR g_ValueIoCardTimeout[] = L"IoCardInitTimeout";

/* What can be in the slot. The distinction drives everything else. */
typedef enum _SB_CARD_TYPE {
    SbCardNone = 0,
    SbCardMemory,               /* SDSC / SDHC / SDXC */
    SbCardIo,                   /* SDIO: Wi-Fi, Bluetooth, GPS */
    SbCardCombo                 /* memory plus IO in one card */
} SB_CARD_TYPE;

typedef enum _SB_DETECT_MODE {
    SbDetectPin = 0,            /* a card-detect GPIO */
    SbDetectPoll                /* no usable pin: poll */
} SB_DETECT_MODE;

typedef struct _SB_SLOT {
    ULONG           SlotIndex;
    SB_CARD_TYPE    CardType;
    SB_DETECT_MODE  DetectMode;
    ULONG           DetectPin;
    ULONG           PowerPin;
    ULONG           InitTimeoutMs;      /* from the type-specific value */
    BOOLEAN         CardPresent;
    BOOLEAN         Nonremovable;
    PDEVICE_OBJECT  ChildPdo;
    ULONG           Insertions;
    ULONG           InitTimeouts;
} SB_SLOT, *PSB_SLOT;

typedef struct _SB_BUS {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SB_SLOT         Slots[SB_MAX_SLOTS];
    ULONG           SlotCount;
    ULONG           PollIntervalMs;
    ULONG           MemCardTimeoutMs;
    ULONG           IoCardTimeoutMs;
    ULONG           Polls;
    BOOLEAN         ResourcesAcquired;
    EX_RUNDOWN_REF  Rundown;
} SB_BUS, *PSB_BUS;

static SB_BUS g_Sb;

/* ------------------------------------------------------------------ */
/* Resources                                                         */
/* ------------------------------------------------------------------ */

/*
 * Detection and power pins are ACPI GPIOs, so the hub is consulted here as it is by GPIO, SPB and
 * HIDSPI.
 * GAP: the resource request and the pin configuration.
 */
static NTSTATUS
SbAcquireResources(_Inout_ PSB_BUS State)
{
    State->ResourcesAcquired = TRUE;
    (VOID)g_ResourceHub;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Card detection                                                    */
/* ------------------------------------------------------------------ */

/*
 * A card-detect pin is the preferred mechanism; polling is the fallback for platforms that wire
 * nothing. The polling interval is a trade: too fast and the CPU is busy checking an empty slot,
 * too slow and the user waits after inserting a card.
 * GAP: the pin read and the debounce on insertion.
 */
static BOOLEAN
SbCardPresent(_Inout_ PSB_BUS State, _In_ PSB_SLOT Slot)
{
    if (Slot->DetectMode == SbDetectPin) {
        /* GAP: read Slot->DetectPin. */
        return Slot->CardPresent;
    }

    State->Polls++;
    (VOID)g_ValuePollInterval;
    return Slot->CardPresent;
}

/* ------------------------------------------------------------------ */
/* Type identification                                               */
/* ------------------------------------------------------------------ */

/*
 * Telling a memory card from an SDIO card is the bus driver's central decision, and it is what
 * makes the two timeouts necessary: the SDIO path may need firmware loading, the memory path does
 * not.
 * GAP: the CMD5 / CMD8 probing sequence that separates the types.
 */
static NTSTATUS
SbIdentifyCard(_Inout_ PSB_BUS State, _Inout_ PSB_SLOT Slot, _In_ SB_CARD_TYPE Detected)
{
    if (!SbCardPresent(State, Slot)) {
        Slot->CardType = SbCardNone;
        return STATUS_NO_MEDIA_IN_DEVICE;
    }

    Slot->CardType = Detected;
    Slot->InitTimeoutMs = (Detected == SbCardIo || Detected == SbCardCombo)
                        ? State->IoCardTimeoutMs
                        : State->MemCardTimeoutMs;
    Slot->CardPresent = TRUE;
    Slot->Insertions++;

    (VOID)g_ValueMemCardTimeout;
    (VOID)g_ValueIoCardTimeout;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Child devices                                                     */
/* ------------------------------------------------------------------ */

/*
 * One PDO per card, and its hardware id decides which driver binds: storage goes to sdstor,
 * an SDIO function to its own driver. A non-removable card is flagged so the volume is not offered
 * as ejectable.
 * GAP: WdfPdoInitAllocate and the hardware id construction.
 */
static NTSTATUS
SbCreateChild(_Inout_ PSB_BUS State, _Inout_ PSB_SLOT Slot)
{
    if (!State->ResourcesAcquired || !Slot->CardPresent) {
        return STATUS_NO_MEDIA_IN_DEVICE;
    }
    if (Slot->ChildPdo != NULL) {
        return STATUS_UNSUCCESSFUL;     /* already enumerated */
    }

    /* GAP: create the PDO for this card type. */
    (VOID)g_ValueNonremovable;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sb, sizeof(g_Sb));
    KeInitializeSpinLock(&g_Sb.Lock);
    ExInitializeRundownProtection(&g_Sb.Rundown);
    g_Sb.PollIntervalMs = 500;
    g_Sb.MemCardTimeoutMs = 1000;
    g_Sb.IoCardTimeoutMs = 5000;        /* firmware load takes far longer */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sb.Self = deviceObject;

    (VOID)SbAcquireResources(&g_Sb);

    /* Slot 0 has a detect pin and a memory card; slot 1 polls and holds an SDIO card. */
    g_Sb.Slots[0].SlotIndex = 0;
    g_Sb.Slots[0].DetectMode = SbDetectPin;
    g_Sb.Slots[0].DetectPin = 20;
    g_Sb.Slots[0].CardPresent = TRUE;
    g_Sb.Slots[1].SlotIndex = 1;
    g_Sb.Slots[1].DetectMode = SbDetectPoll;
    g_Sb.Slots[1].CardPresent = TRUE;
    g_Sb.SlotCount = 2;

    (VOID)SbIdentifyCard(&g_Sb, &g_Sb.Slots[0], SbCardMemory);
    (VOID)SbIdentifyCard(&g_Sb, &g_Sb.Slots[1], SbCardIo);
    (VOID)SbCreateChild(&g_Sb, &g_Sb.Slots[0]);

    /* The KMDF bus registration is a GAP: wdf.h is not in this header set, so the PDO creation and
     * the child list reporting are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SbPassThrough;
    return STATUS_SUCCESS;
}
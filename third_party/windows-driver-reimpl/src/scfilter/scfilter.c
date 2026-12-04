/*
 * scfilter.c — Clean-room C reimplementation of Microsoft's scfilter.sys
 *               ("Microsoft Smart Card Reader Filter Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Smart Card Reader Filter Driver"; two DLLs
 *    - ntoskrnl and WDFLDR (KMDF).
 * 2. A smart card reader (a USB CCID device) may have several slots and may have no
 *    card in it. The layers above - the smart card service, and the user-mode CCID
 *    driver - need to know WHICH CARD is in WHICH READER. scfilter is the filter on
 *    the reader stack that detects and tracks card presence: it polls card status and,
 *    when a card appears, CREATES A PDO for it. That is why a "smart card" device
 *    node exists in the system at all.
 * 3. Strings:
 *      SCFILTER\CID_  - the hardware-id prefix of a detected card, so each card
 *          becomes a device like SCFILTER\CID_xxx.
 *      Sc_Filter_%02d - the instance name, one reader per index.
 *      {892EDE5E-BE49-443c-A0B3-005D74F2D69C}\ScFilter - the device interface guid
 *          the smart card service enumerates.
 *      the SDDL gives SYSTEM, Administrators AND LocalService full control. Compare
 *          vmgid, where LocalService had only read/write/execute: the smart card
 *          service needs to drive the card and manage sessions, so it needs more.
 * 4. Note the division of labour with usbccid: that one speaks the CCID protocol,
 *    this one handles card PRESENCE - it sits above CCID, at the card semantic level.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The status query command and its period.
 *  - The full construction of the PDO hardware id after CID.
 *  - Multi-slot readers.
 *  - The interface to the user-mode CCID driver.
 *  - The device interface definition.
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

#define SC_POOL_TAG 0x66637373u   /* 'sscf' */
#define SC_MAX_CARDS 8

/* Observed strings. */
static const WCHAR g_HardwareIdPrefix[] = L"SCFILTER\\CID_";
static const WCHAR g_InstanceFormat[] = L"Sc_Filter_%02d";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)";

/* Card states, from the CCID/SCard world. */
typedef enum _SC_CARD_STATE {
    ScAbsent = 0,
    ScPresent,
    ScNegotiable,               /* a card is there, protocol not yet agreed */
    ScMute,                     /* no response */
    ScUnknown
} SC_CARD_STATE;

/* One slot on one reader. A card in it becomes a PDO. */
typedef struct _SC_SLOT {
    ULONG           ReaderIndex;
    ULONG           SlotIndex;
    SC_CARD_STATE   State;
    PDEVICE_OBJECT  CardPdo;        /* SCFILTER\CID_... device */
    WCHAR           AtcId[32];      /* card identifier reported by the reader */
    BOOLEAN         PdoPresent;
} SC_SLOT, *PSC_SLOT;

typedef struct _SC_STATE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    KSPIN_LOCK      Lock;
    KTIMER          PollTimer;
    KDPC            PollDpc;
    SC_SLOT         Slots[SC_MAX_CARDS];
    ULONG           SlotCount;
    ULONG           Insertions;
    ULONG           Removals;
    BOOLEAN         EnablePolling;
    EX_RUNDOWN_REF  Rundown;
} SC_STATE, *PSC_STATE;

static SC_STATE g_Sc;

/* ------------------------------------------------------------------ */
/* Card presence                                                     */
/* ------------------------------------------------------------------ */

/*
 * A card appearing means a PDO appears; a card leaving means the PDO goes away. The
 * NEGOTIABLE state is the intermediate one where a card is physically present but
 * the transmission protocol has not been agreed yet - treating it as PRESENT too
 * early would hand the upper layers a card it cannot talk to.
 */
static NTSTATUS
ScOnStateChange(_Inout_ PSC_STATE State, _Inout_ PSC_SLOT Slot, _In_ SC_CARD_STATE NewState)
{
    BOOLEAN hadCard = (Slot->State == ScPresent || Slot->State == ScNegotiable);
    BOOLEAN hasCard = (NewState == ScPresent || NewState == ScNegotiable);

    if (hadCard == hasCard) {
        Slot->State = NewState;
        return STATUS_SUCCESS;
    }

    if (hasCard && !Slot->PdoPresent) {
        /* GAP: WdfPdoInitAllocate + WdfDeviceCreatePdo with hardware id
         * "SCFILTER\CID_<id>". */
        Slot->PdoPresent = TRUE;
        State->Insertions++;
        (VOID)g_HardwareIdPrefix;
    } else if (!hasCard && Slot->PdoPresent) {
        /* GAP: removing the PDO, which also removes the card device node. */
        Slot->PdoPresent = FALSE;
        Slot->CardPdo = NULL;
        State->Removals++;
    }

    Slot->State = NewState;
    return STATUS_SUCCESS;
}

static NTSTATUS
ScAddSlot(_Inout_ PSC_STATE State, _In_ ULONG ReaderIndex, _In_ ULONG SlotIndex)
{
    KIRQL irql;
    PSC_SLOT slot;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SlotCount >= SC_MAX_CARDS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    slot = &State->Slots[State->SlotCount++];
    RtlZeroMemory(slot, sizeof(*slot));
    slot->ReaderIndex = ReaderIndex;
    slot->SlotIndex = SlotIndex;
    slot->State = ScAbsent;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_InstanceFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Polling                                                           */
/* ------------------------------------------------------------------ */

/*
 * Card presence is POLLED: CCID can interrupt on card insertion in principle, but
 * not every reader is reliable, so a periodic status request is the portable route.
 * GAP: the status command and the poll period.
 */
static VOID
ScPollDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    PSC_STATE state = (PSC_STATE)Context;
    LARGE_INTEGER due;
    ULONG i;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (state == NULL || !state->EnablePolling) {
        return;
    }

    for (i = 0; i < state->SlotCount; i++) {
        /* GAP: the CCID "Get Slot Status" exchange, then */
        (VOID)ScOnStateChange(state, &state->Slots[i], state->Slots[i].State);
    }

    due.QuadPart = -((LONGLONG)1000 * 10000);   /* 1 s, provisional */
    KeSetTimer(&state->PollTimer, due, &state->PollDpc);
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
ScDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the interface the smart card service uses. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
ScPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PSC_STATE state = (PSC_STATE)DeviceObject->DeviceExtension;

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

    RtlZeroMemory(&g_Sc, sizeof(g_Sc));
    KeInitializeSpinLock(&g_Sc.Lock);
    ExInitializeRundownProtection(&g_Sc.Rundown);
    KeInitializeTimer(&g_Sc.PollTimer);
    KeInitializeDpc(&g_Sc.PollDpc, ScPollDpc, &g_Sc);
    g_Sc.EnablePolling = TRUE;

    status = IoCreateDevice(DriverObject, sizeof(SC_STATE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sc.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Sc;

    /* One single-slot reader, card inserted then removed. */
    (VOID)ScAddSlot(&g_Sc, 0, 0);
    (VOID)ScOnStateChange(&g_Sc, &g_Sc.Slots[0], ScNegotiable);
    (VOID)ScOnStateChange(&g_Sc, &g_Sc.Slots[0], ScPresent);
    (VOID)ScOnStateChange(&g_Sc, &g_Sc.Slots[0], ScAbsent);

    (VOID)g_Sddl;
    /* KMDF registration is a GAP: wdf.h is not in this header set, so
     * WdfDriverCreate / WdfFdoInitAllocate are recorded, not approximated. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ScPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ScPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = ScDeviceControl;
    return STATUS_SUCCESS;
}
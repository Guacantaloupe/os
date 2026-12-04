/*
 * sdstor.c — Clean-room C reimplementation of Microsoft's sdstor.sys
 *            ("SD Storage Class Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "SD Storage Class Driver"; two DLLs - ntoskrnl and HAL.
 * 2. It is the class driver between the SD host controller miniport and the storage stack: the
 *    file system and volume manager above, the controller below. The HAL import is there for
 *    precise timing, because SD initialisation has hard timing requirements - 74 clocks after
 *    power-up, command timeouts, voltage settling.
 * 3. SdCmdFlags and SdAppCmdFlags correspond to the two command namespaces of SD: CMD0 to CMD63,
 *    and the application commands which must be preceded by CMD55. Having two flag sets is the
 *    protocol's own design rather than this driver's choice.
 * 4. HackFlags is the most candid string name in this whole project. Many compatibility switches
 *    have appeared here - usbflags, DisableRecursionFix, UseLegacyKdnic, DebounceModelOverride -
 *    but none simply calls itself a hack. The reason SD needs so many is that the specification has
 *    evolved through SDSC, SDHC, SDXC and SDUC while a great many cards do not follow it closely:
 *    timing, command responses and error codes vary per vendor, so the driver has to patch per card
 *    behaviour or it will work with some cards and not others.
 * 5. The general observation: a card class driver is a victim of loose conformance. Where the
 *    specification allows variety and vendors deviate to save cost, the code contains nearly as
 *    much patching as implementing - HackFlags merely admits it.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - What each hack does.
 *  - The full initialisation state machine.
 *  - UHS high-speed support.
 *  - The interface to the host controller miniport.
 *  - How the boot partition is handled.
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
#ifndef STATUS_DEVICE_NOT_READY
#define STATUS_DEVICE_NOT_READY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define SD_POOL_TAG 0x74647373u   /* 'ssdt' */
#define SD_BLOCK_SIZE 512

/* Observed strings. */
static const WCHAR g_ValueSdCmdFlags[] = L"SdCmdFlags";
static const WCHAR g_ValueSdAppCmdFlags[] = L"SdAppCmdFlags";
static const WCHAR g_ValueHackFlags[] = L"HackFlags";
static const WCHAR g_BootMarker[] = L" [BOOT 1]";
static const WCHAR g_ParametersKey[] = L"Parameters";

/* The command namespaces: application commands need the CMD55 prefix. */
#define SD_CMD_GO_IDLE_STATE    0
#define SD_CMD_SEND_IF_COND     8
#define SD_CMD_ALL_SEND_CID     2
#define SD_CMD_SEND_RELATIVE    3
#define SD_CMD_SELECT_CARD      7
#define SD_CMD_READ_SINGLE      17
#define SD_CMD_READ_MULTIPLE    18
#define SD_CMD_WRITE_SINGLE     24
#define SD_CMD_APP_CMD          55
#define SD_ACMD_SD_SEND_OP_COND 41

/* Compatibility patches, each one a deviation seen in the field. */
#define SD_HACK_SKIP_74_CLOCKS      0x0001u
#define SD_HACK_IGNORE_CMD8         0x0002u
#define SD_HACK_FORCE_BYTE_ADDRESS  0x0004u
#define SD_HACK_NO_HIGH_SPEED       0x0008u

typedef enum _SD_STATE {
    SdStateIdle = 0,
    SdStateVoltageChecked,
    SdStateReady,
    SdStateIdentified,
    SdStateTransfer
} SD_STATE;

typedef struct _SD_CARD {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SD_STATE        State;
    ULONG           HackFlags;
    ULONG           SdCmdFlags;
    ULONG           SdAppCmdFlags;
    ULONG           Rca;                /* relative card address, from CMD3 */
    ULONG           Cid[4];
    ULONG           CapacityBlocks;
    ULONG           Timeouts;
    ULONG           CommandCount;
    BOOLEAN         IsHighCapacity;     /* SDHC/SDXC use block addressing */
    BOOLEAN         BootPartition;
    EX_RUNDOWN_REF  Rundown;
} SD_CARD, *PSD_CARD;

static SD_CARD g_Sd;

/* ------------------------------------------------------------------ */
/* Command issue                                                     */
/* ------------------------------------------------------------------ */

/*
 * Application commands are not a separate opcode range: they are ordinary commands issued after
 * CMD55 has switched the card into that mode. Forgetting the prefix is the classic SD bug, and it
 * fails silently because the card simply ignores an unknown ACMD.
 * GAP: the host controller's transfer call and the response types.
 */
static NTSTATUS
SdIssueCommand(_Inout_ PSD_CARD State, _In_ ULONG Command, _In_ ULONG Argument,
               _In_ BOOLEAN IsAppCommand, _Out_ PULONG Response)
{
    State->CommandCount++;

    if (IsAppCommand) {
        /* CMD55 must precede every ACMD. */
        State->SdAppCmdFlags |= 0x1;
    }

    switch (Command) {
    case SD_CMD_GO_IDLE_STATE:
        State->State = SdStateIdle;
        break;
    case SD_CMD_SEND_IF_COND:
        if ((State->HackFlags & SD_HACK_IGNORE_CMD8) != 0) {
            /* A card that does not answer CMD8 is pre-SDHC. */
            State->IsHighCapacity = FALSE;
        }
        State->State = SdStateVoltageChecked;
        break;
    case SD_ACMD_SD_SEND_OP_COND:
        State->State = SdStateReady;
        break;
    case SD_CMD_ALL_SEND_CID:
        State->Cid[0] = Response != NULL ? *Response : 0;
        State->State = SdStateIdentified;
        break;
    case SD_CMD_SEND_RELATIVE:
        State->Rca = Response != NULL ? *Response : 0;
        break;
    case SD_CMD_SELECT_CARD:
        State->State = SdStateTransfer;
        break;
    default:
        break;
    }

    (VOID)g_ValueSdCmdFlags;
    (VOID)g_ValueSdAppCmdFlags;
    (VOID)Argument;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Initialisation                                                    */
/* ------------------------------------------------------------------ */

/*
 * The sequence is fixed by the specification, and the hacks exist because the specification is not
 * always followed. Each one is a field-observed deviation rather than an optimisation.
 * GAP: the 74-clock delay and the voltage settling wait.
 */
static NTSTATUS
SdInitialize(_Inout_ PSD_CARD State)
{
    ULONG response = 0;

    if ((State->HackFlags & SD_HACK_SKIP_74_CLOCKS) == 0) {
        /* GAP: wait 74 clocks after power-up before the first command. */
    }

    (VOID)SdIssueCommand(State, SD_CMD_GO_IDLE_STATE, 0, FALSE, NULL);
    (VOID)SdIssueCommand(State, SD_CMD_SEND_IF_COND, 0x1AA, FALSE, &response);
    (VOID)SdIssueCommand(State, SD_ACMD_SD_SEND_OP_COND, 0x40FF8000, TRUE, &response);
    (VOID)SdIssueCommand(State, SD_CMD_ALL_SEND_CID, 0, FALSE, &response);

    /* A card that answered CMD8 with the check pattern is SDHC or later. */
    if (response == 0x1AA) {
        State->IsHighCapacity = TRUE;
    }
    if ((State->HackFlags & SD_HACK_FORCE_BYTE_ADDRESS) != 0) {
        State->IsHighCapacity = FALSE;      /* some cards lie about being high capacity */
    }

    (VOID)SdIssueCommand(State, SD_CMD_SEND_RELATIVE, 0, FALSE, &response);
    (VOID)SdIssueCommand(State, SD_CMD_SELECT_CARD, State->Rca, FALSE, &response);

    (VOID)g_ValueHackFlags;
    return (State->State == SdStateTransfer) ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

/* ------------------------------------------------------------------ */
/* Block I/O                                                         */
/* ------------------------------------------------------------------ */

/*
 * Addressing is where the high-capacity hack bites: pre-SDHC cards take a BYTE address in the
 * command argument while SDHC and later take a BLOCK address. Getting that wrong does not fail -
 * it reads the wrong place - so the hack to force byte addressing matters.
 */
static NTSTATUS
SdReadBlocks(_Inout_ PSD_CARD State, _In_ ULONG BlockAddress, _In_ ULONG BlockCount,
             _Out_writes_(BlockCount * SD_BLOCK_SIZE) UCHAR *Buffer)
{
    ULONG argument;

    if (State->State != SdStateTransfer || Buffer == NULL || BlockCount == 0) {
        return STATUS_DEVICE_NOT_READY;
    }

    argument = State->IsHighCapacity ? BlockAddress : (BlockAddress * SD_BLOCK_SIZE);

    if (BlockCount == 1) {
        return SdIssueCommand(State, SD_CMD_READ_SINGLE, argument, FALSE, NULL);
    }
    return SdIssueCommand(State, SD_CMD_READ_MULTIPLE, argument, FALSE, NULL);
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR block[SD_BLOCK_SIZE];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sd, sizeof(g_Sd));
    KeInitializeSpinLock(&g_Sd.Lock);
    ExInitializeRundownProtection(&g_Sd.Rundown);
    g_Sd.State = SdStateIdle;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sd.Self = deviceObject;

    /* A card that needs the CMD8 hack, then initialisation and one block read. */
    g_Sd.HackFlags = SD_HACK_IGNORE_CMD8;
    g_Sd.CapacityBlocks = 1024;
    (VOID)SdInitialize(&g_Sd);
    RtlZeroMemory(block, sizeof(block));
    (VOID)SdReadBlocks(&g_Sd, 0, 1, block);

    (VOID)g_BootMarker;
    (VOID)g_ParametersKey;
    (VOID)g_ValueHackFlags;
    /* The host controller interface is a GAP: sdhc.h is not in this header set, so the transfer
     * calls are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SdPassThrough;
    return STATUS_SUCCESS;
}
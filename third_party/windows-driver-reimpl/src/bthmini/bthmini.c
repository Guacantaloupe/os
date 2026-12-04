/*
 * bthmini.c — Clean-room C reimplementation of Microsoft's BthMini.sys
 *              ("Bluetooth Transport Extensibility Miniport Driver", 92 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bluetooth Transport Extensibility Miniport Driver"; three DLLs - ntoskrnl,
 *    WppRecorder and WDFLDR.
 * 2. BthCoreCx in the string table settles it: Bluetooth Core Class Extension. The stack runs from
 *    profiles in user mode, down through bthport (L2CAP and HCI commands), down through THIS driver -
 *    the transport extensibility layer - down to a transport driver for USB, UART, SDIO or PCIe, and then
 *    the controller. "Transport extensibility" means exactly that: a Bluetooth controller may hang off
 *    any of those buses and bthport must not care which.
 * 3. ExpectedLengthMin is the string worth the most attention. Every HCI event code has a fixed payload
 *    length, and a controller may send an event of the wrong length because of a firmware bug or line
 *    noise. Without the check the bytes get parsed as parameters and an upper layer reads past the end -
 *    which makes this one of the most important robustness checks at the HCI layer.
 * 4. TELASSERT appears for the FOURTH time here, after ksecdd (round 154), hidspi (round 212) and
 *    IntelPMT (round 220). Four domains - cryptography, input, telemetry boards and now Bluetooth - so it
 *    is confirmed as a cross-component integrity assertion that comes from a shared header rather than
 *    being any one team's private macro.
 * 5. BthMiniVerifierDisable is the escape hatch for Driver Verifier, and the ETW channel
 *    Microsoft-Windows-Bluetooth-Bthmini/Operational is the operational log.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full HCI command and event set.
 *  - The controller initialisation sequence.
 *  - The interface to the transport drivers.
 *  - The ETW event fields.
 *  - How verifier integration works.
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

#define BT_POOL_TAG 0x696d6874u   /* 'thmi' */
#define BT_MAX_EVENT 260
#define BT_MAX_COMMANDS 8

/* Observed strings. */
static const WCHAR g_ClassExtension[] = L"BthCoreCx";
static const WCHAR g_EtwChannel[] = L"Microsoft-Windows-Bluetooth-Bthmini/Operational";
static const WCHAR g_ValueVerifierDisable[] = L"BthMiniVerifierDisable";
static const WCHAR g_ValueExpectedLengthMin[] = L"ExpectedLengthMin";
static const WCHAR g_TelAssert[] = L"TELASSERT";
static const WCHAR g_ParametersKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\BthMini\\Parameters";

/* The transports a Bluetooth controller can sit on. */
typedef enum _BT_TRANSPORT {
    BtTransportUsb = 0,
    BtTransportUart,
    BtTransportSdio,
    BtTransportPcie
} BT_TRANSPORT;

/* The few HCI event codes this skeleton needs, with their minimum lengths. */
typedef enum _BT_EVENT {
    BtEventCommandComplete = 0x0E,
    BtEventCommandStatus = 0x0F,
    BtEventHardwareError = 0x10,
    BtEventNumberOfCompletedPackets = 0x13
} BT_EVENT;

typedef struct _BT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BT_TRANSPORT    Transport;
    ULONG           EventsReceived;
    ULONG           LengthRejects;
    ULONG           HardwareErrors;
    ULONG           CommandsSent;
    ULONG           VerifierChecks;
    BOOLEAN         Initialized;
    BOOLEAN         VerifierDisabled;
    EX_RUNDOWN_REF  Rundown;
} BT_STATE, *PBT_STATE;

static BT_STATE g_Bt;

/* ------------------------------------------------------------------ */
/* Transport                                                         */
/* ------------------------------------------------------------------ */

/*
 * Which bus the controller is on changes nothing above this layer - that is the entire point of the
 * driver. The transport driver hands up events and takes down commands.
 * GAP: the transport interface and the HCI Reset sequence.
 */
static NTSTATUS
BtSelectTransport(_Inout_ PBT_STATE State, _In_ BT_TRANSPORT Transport)
{
    switch (Transport) {
    case BtTransportUsb:
    case BtTransportUart:
    case BtTransportSdio:
    case BtTransportPcie:
        State->Transport = Transport;
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }

    (VOID)g_ClassExtension;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* HCI event validation                                              */
/* ------------------------------------------------------------------ */

/*
 * The minimum length per event code. A controller that sends a short event is not something to be
 * tolerated: the payload would be read as parameters past its end, which is how an HCI bug becomes a
 * memory-safety bug three layers up.
 * GAP: the full event table, which runs to dozens of codes.
 */
static ULONG
BtExpectedLength(_In_ BT_EVENT Event)
{
    switch (Event) {
    case BtEventCommandComplete:
        return 3;                   /* num packets + opcode, then parameters */
    case BtEventCommandStatus:
        return 4;
    case BtEventHardwareError:
        return 1;
    case BtEventNumberOfCompletedPackets:
        return 1;
    default:
        return 0;
    }

    (VOID)g_ValueExpectedLengthMin;
}

static NTSTATUS
BtOnEvent(_Inout_ PBT_STATE State, _In_ UCHAR EventCode, _In_ ULONG Length,
          _In_reads_(Length) const UCHAR *Payload)
{
    ULONG expected;

    if (Payload == NULL || Length == 0 || Length > BT_MAX_EVENT) {
        State->LengthRejects++;
        return STATUS_INVALID_PARAMETER;
    }

    expected = BtExpectedLength((BT_EVENT)EventCode);
    if (expected != 0 && Length < expected) {
        State->LengthRejects++;
        return STATUS_UNSUCCESSFUL;     /* short event: refuse it, do not parse it */
    }

    State->EventsReceived++;
    if (EventCode == (UCHAR)BtEventHardwareError) {
        State->HardwareErrors++;
    }

    (VOID)g_TelAssert;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

/*
 * Commands go down to the transport and their completions come back as events. The pairing is what makes
 * the command/event model work: a command with no completion means a wedged controller, not a slow one.
 * GAP: the command packet format and the transport submission.
 */
static NTSTATUS
BtSendCommand(_Inout_ PBT_STATE State, _In_ USHORT Opcode, _In_ ULONG ParameterLength)
{
    if (!State->Initialized && Opcode != 0x0C03 /* HCI_Reset */) {
        return STATUS_UNSUCCESSFUL;     /* nothing is valid before the reset */
    }
    if (ParameterLength > 255) {
        return STATUS_INVALID_PARAMETER; /* the HCI parameter length is one byte */
    }

    State->CommandsSent++;
    if (Opcode == 0x0C03) {
        State->Initialized = TRUE;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Verifier                                                          */
/* ------------------------------------------------------------------ */

/*
 * Driver Verifier imposes extra checks on this driver, and the switch exists because those checks
 * sometimes have to be turned off to tell a real bug from a verifier artefact.
 */
static VOID
BtSetVerifier(_Inout_ PBT_STATE State, _In_ BOOLEAN Disable)
{
    State->VerifierDisabled = Disable;
    State->VerifierChecks++;
    (VOID)g_ValueVerifierDisable;
    (VOID)g_ParametersKey;
    (VOID)g_EtwChannel;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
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
    UCHAR eventPayload[8];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bt, sizeof(g_Bt));
    KeInitializeSpinLock(&g_Bt.Lock);
    ExInitializeRundownProtection(&g_Bt.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bt.Self = deviceObject;

    /* A USB controller: reset, then a command, then a well-formed and a malformed event. */
    (VOID)BtSelectTransport(&g_Bt, BtTransportUsb);
    (VOID)BtSendCommand(&g_Bt, 0x0C03, 0);

    RtlZeroMemory(eventPayload, sizeof(eventPayload));
    (VOID)BtOnEvent(&g_Bt, (UCHAR)BtEventCommandComplete, sizeof(eventPayload), eventPayload);
    (VOID)BtOnEvent(&g_Bt, (UCHAR)BtEventCommandStatus, 1, eventPayload);   /* too short */

    BtSetVerifier(&g_Bt, FALSE);

    /* The KMDF registration and the transport interface are GAPs: wdf.h and bthx.h are not in this header
     * set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BtPassThrough;
    return STATUS_SUCCESS;
}
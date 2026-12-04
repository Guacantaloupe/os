/*
 * usbser.c — Clean-room C reimplementation of Microsoft's usbser.sys
 *             ("USB Serial Driver", 128 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Serial Driver"; five DLLs - ntoskrnl, HAL, USBD, WppRecorder and WDFLDR.
 * 2. This is CDC-ACM - Communications Device Class, Abstract Control Model - the USB-IF standard for pretending to be a
 *    serial port. Three different physical paths now end at the same COM port abstraction: bthmodem for Bluetooth
 *    RFCOMM (round 252), serial.sys for a real 16550 (round 255), and this for USB.
 * 3. The class is defined by having TWO interfaces: a communication interface for control (line coding, modem status)
 *    and a data interface for the byte stream over bulk endpoints. That is why USBD is imported - the control transfers
 *    are URBs the driver has to build itself, while data rides the bulk pipes.
 * 4. IdleUsbSelectiveSuspendPolicy and IdleTimeout are the power story. Selective suspend lets one device drop to low
 *    power while the bus stays up, which matters most for exactly the devices that sit idle: a cellular module's AT
 *    channel, a GPS receiver emitting one NMEA sentence every few seconds, an industrial sensor polled rarely. The
 *    policy switch exists because some devices cannot wake correctly from suspend - firmware bugs - and users need to
 *    turn it off.
 * 5. The real-world picture is worth recording. An LTE module typically exposes several interfaces: a CDC-ACM for AT
 *    commands (this driver), a CDC-ECM or NCM for network data, and a vendor-private one for diagnostics or firmware
 *    update. So the WWAN service manages its connection by sending AT commands over a serial port this driver provides -
 *    which explains \Device\WwanProt in ndisuio (round 240): the WWAN stack needs both a network interface and a control
 *    channel, and the control channel is often a serial port.
 * 6. The %ws%03d format builds names like USBSER000, with three-digit zero padding so the names stay the same length
 *    and sort and align in logs - the same per-instance naming as HidSpiCx, with a little more care about ordering.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full CDC class request set.
 *  - Binding the two interfaces.
 *  - Selective suspend implementation.
 *  - Line state mapping.
 *  - Registration with SERIALCOMM.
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

#define US_POOL_TAG 0x73627375u   /* 'usbs' */
#define US_MAX_PORTS 4
#define US_MAX_TRANSFER 256

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\USBSER";
static const WCHAR g_NameFormat[] = L"%ws%03d";
static const WCHAR g_ValueSuspendPolicy[] = L"IdleUsbSelectiveSuspendPolicy";
static const WCHAR g_ValueIdleTimeout[] = L"IdleTimeout";

/* CDC defines these two interfaces, and the split is the class's defining feature. */
typedef enum _US_INTERFACE {
    UsInterfaceCommunication = 0,   /* control: line coding, modem status */
    UsInterfaceData                 /* the byte stream over bulk pipes */
} US_INTERFACE;

/* The modem status bits CDC reports through a SERIAL_STATE notification. */
#define US_STATE_DCD    0x01
#define US_STATE_DSR    0x02
#define US_STATE_BREAK  0x04
#define US_STATE_RI     0x08
#define US_STATE_CTS    0x10

/* One CDC-ACM port. */
typedef struct _US_PORT {
    ULONG       PortIndex;
    WCHAR       DeviceName[16];     /* USBSER000 style */
    ULONG       BaudRate;
    UCHAR       LineCoding[7];      /* CDC SET_LINE_CODING payload */
    ULONG       SerialState;
    ULONG       BytesIn;
    ULONG       BytesOut;
    ULONG       IdleMs;
    ULONG       Suspends;
    BOOLEAN     ControlOpen;
    BOOLEAN     DataOpen;
    BOOLEAN     SelectiveSuspendAllowed;
} US_PORT, *PUS_PORT;

typedef struct _US_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    US_PORT         Ports[US_MAX_PORTS];
    ULONG           PortCount;
    ULONG           IdleTimeoutMs;
    ULONG           ControlTransfers;
    ULONG           SuspendResumes;
    ULONG           WakeFailures;
    BOOLEAN         SuspendPolicyEnabled;
    EX_RUNDOWN_REF  Rundown;
} US_STATE, *PUS_STATE;

static US_STATE g_Us;

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

/*
 * Both interfaces must be open before the port works: control alone gives no data path, data alone cannot be configured.
 * A driver that treated them as independent would hand an application a port that reads nothing.
 * GAP: the USB configuration selection and the interface binding.
 */
static NTSTATUS
UsAddPort(_Inout_ PUS_STATE State, _In_ ULONG PortIndex, _Out_ PULONG OutPortIndex)
{
    KIRQL irql;
    PUS_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= US_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = PortIndex;
    /* USBSER000, USBSER001: three-digit padding keeps the names comparable. */
    port->DeviceName[0] = L'U'; port->DeviceName[1] = L'S'; port->DeviceName[2] = L'B';
    port->DeviceName[3] = L'S'; port->DeviceName[4] = L'E'; port->DeviceName[5] = L'R';
    port->DeviceName[6] = (WCHAR)(L'0' + ((PortIndex / 100) % 10));
    port->DeviceName[7] = (WCHAR)(L'0' + ((PortIndex / 10) % 10));
    port->DeviceName[8] = (WCHAR)(L'0' + (PortIndex % 10));
    port->SelectiveSuspendAllowed = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *OutPortIndex = port->PortIndex;
    (VOID)g_DeviceName;
    (VOID)g_NameFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Interfaces                                                        */
/* ------------------------------------------------------------------ */

static NTSTATUS
UsOpenInterface(_Inout_ PUS_STATE State, _In_ ULONG PortIndex, _In_ US_INTERFACE Interface)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PUS_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        if (Interface == UsInterfaceCommunication) {
            port->ControlOpen = TRUE;
        } else if (Interface == UsInterfaceData) {
            port->DataOpen = TRUE;
        } else {
            return STATUS_INVALID_PARAMETER;
        }
        return (port->ControlOpen && port->DataOpen) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* CDC control                                                       */
/* ------------------------------------------------------------------ */

/*
 * SET_LINE_CODING is the CDC request that carries baud rate, stop bits, parity and data bits in one seven-byte payload -
 * which is why it is kept as raw bytes here: the layout is the specification's, not ours.
 * GAP: the class request over the default control pipe.
 */
static NTSTATUS
UsSetLineCoding(_Inout_ PUS_STATE State, _In_ ULONG PortIndex, _In_reads_(7) const UCHAR *Coding)
{
    ULONG i;

    if (Coding == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    State->ControlTransfers++;

    for (i = 0; i < State->PortCount; i++) {
        PUS_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        if (!port->ControlOpen) {
            return STATUS_UNSUCCESSFUL;     /* no control interface, no configuration */
        }
        RtlCopyMemory(port->LineCoding, Coding, 7);
        port->BaudRate = (ULONG)Coding[0] | ((ULONG)Coding[1] << 8) |
                         ((ULONG)Coding[2] << 16) | ((ULONG)Coding[3] << 24);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * The SERIAL_STATE notification is how CDC reports DCD, DSR, break, ring and CTS - the RS-232 control lines, carried as a
 * USB interrupt notification instead of wires.
 */
static VOID
UsOnSerialState(_Inout_ PUS_STATE State, _In_ ULONG PortIndex, _In_ ULONG StateBits)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex == PortIndex) {
            State->Ports[i].SerialState = StateBits;
            /* Break and ring indicator are what applications watch for. */
            (VOID)US_STATE_BREAK;
            (VOID)US_STATE_RI;
            (VOID)US_STATE_DCD;
            (VOID)US_STATE_DSR;
            (VOID)US_STATE_CTS;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Data                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
UsWrite(_Inout_ PUS_STATE State, _In_ ULONG PortIndex,
        _In_reads_(Length) const UCHAR *Data, _In_ ULONG Length)
{
    ULONG i;

    if (Data == NULL || Length == 0 || Length > US_MAX_TRANSFER) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->PortCount; i++) {
        PUS_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        if (!port->DataOpen) {
            return STATUS_UNSUCCESSFUL;     /* no data interface: nowhere to send */
        }
        port->BytesOut += Length;
        port->IdleMs = 0;                   /* traffic resets the idle clock */
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Selective suspend                                                 */
/* ------------------------------------------------------------------ */

/*
 * A cellular AT channel or a GPS receiver can sit idle for minutes, and suspending it is what saves the battery. But some
 * devices cannot wake correctly, so the policy is a switch rather than an assumption - and a wake failure is counted,
 * because that is the evidence a user needs to decide to turn it off.
 */
static NTSTATUS
UsTick(_Inout_ PUS_STATE State, _In_ ULONG ElapsedMs)
{
    ULONG i;

    if (!State->SuspendPolicyEnabled) {
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->PortCount; i++) {
        PUS_PORT port = &State->Ports[i];

        if (!port->SelectiveSuspendAllowed) {
            continue;
        }
        port->IdleMs += ElapsedMs;
        if (State->IdleTimeoutMs != 0 && port->IdleMs >= State->IdleTimeoutMs) {
            port->Suspends++;
            port->IdleMs = 0;
            /* GAP: the USB select-configuration / idle IRP. */
        }
    }

    (VOID)g_ValueSuspendPolicy;
    (VOID)g_ValueIdleTimeout;
    return STATUS_SUCCESS;
}

static VOID
UsOnResume(_Inout_ PUS_STATE State, _In_ ULONG PortIndex, _In_ BOOLEAN WokeUp)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortIndex != PortIndex) {
            continue;
        }
        if (WokeUp) {
            State->SuspendResumes++;
        } else {
            State->WakeFailures++;          /* the reason the policy switch exists */
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portIndex = 0;
    UCHAR coding[7];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Us, sizeof(g_Us));
    KeInitializeSpinLock(&g_Us.Lock);
    ExInitializeRundownProtection(&g_Us.Rundown);
    g_Us.IdleTimeoutMs = 5000;
    g_Us.SuspendPolicyEnabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_SERIAL_PORT,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Us.Self = deviceObject;

    /* A cellular module's AT channel at 115200 8N1: control first, then data. */
    (VOID)UsAddPort(&g_Us, 0, &portIndex);
    (VOID)UsOpenInterface(&g_Us, portIndex, UsInterfaceCommunication);
    (VOID)UsOpenInterface(&g_Us, portIndex, UsInterfaceData);

    RtlZeroMemory(coding, sizeof(coding));
    coding[0] = 0x00; coding[1] = 0xC2; coding[2] = 0x01; coding[3] = 0x00;   /* 115200 */
    coding[4] = 0;                      /* one stop bit */
    coding[5] = 0;                      /* no parity */
    coding[6] = 8;                      /* eight data bits */
    (VOID)UsSetLineCoding(&g_Us, portIndex, coding);

    UsOnSerialState(&g_Us, portIndex, US_STATE_DCD | US_STATE_DSR | US_STATE_CTS);
    (VOID)UsWrite(&g_Us, portIndex, coding, sizeof(coding));   /* one AT-style frame out */
    (VOID)UsTick(&g_Us, 6000);          /* idle long enough to suspend */
    UsOnResume(&g_Us, portIndex, TRUE);

    /* The KMDF registration, the USBD interface and the SERIALCOMM registration are GAPs: wdf.h, usbdlib.h and the serial
     * headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UsPassThrough;
    return STATUS_SUCCESS;
}
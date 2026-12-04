/*
 * bthmodem.c — Clean-room C reimplementation of Microsoft's bthmodem.sys
 *               ("Bluetooth Communications Driver", 112 KB, 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bluetooth Communications Driver"; two DLLs - ntoskrnl and WppRecorder. Strings:
 *    \Device\BTHMS_RFCOMM, PortName, SERIALCOMM, Encrypted.
 * 2. SERIALCOMM is the judgement. That is the registry key listing every COM port on the machine, and PortName is
 *    the per-instance name. So this driver makes a Bluetooth RFCOMM channel LOOK LIKE a serial port, which means
 *    any old program that only knows how to open COM3 - GPS software, a POS terminal, an industrial protocol tool -
 *    works over Bluetooth without a code change.
 *    It is the third case in this project of an old interface wrapping a new transport: circlass gives raw IR
 *    pulses, afunix gives socket semantics over local IPC, and this gives a COM port over RFCOMM.
 * 3. RFCOMM is Bluetooth's serial emulation profile over L2CAP, and it exists because classic Bluetooth
 *    peripherals - GPS receivers emitting NMEA, HC-05 style serial modules, POS terminals, glucose meters - all
 *    speak protocols that ASSUME a serial port.
 * 4. Encrypted matters because serial emulation carries no security of its own: if the RFCOMM link is not encrypted,
 *    anyone nearby can read it. Exposing the property lets the user or a policy refuse an unencrypted link -
 *    the same concern TsUsbFlt has about USB redirection and mslldp about neighbour discovery.
 * 5. The interesting technical detail is the baud-rate lie. A serial application sets 9600, and on RFCOMM that
 *    number is meaningless because the link rate is the link's business and far higher. The driver accepts the
 *    setting and does nothing with it - and refusing an unknown rate would make the old program fail outright,
 *    so pretending success is the correct behaviour here. The job of an emulation layer is to make the layer above
 *    unable to tell the difference, the same reason UdeCx can pretend to be a USB device.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - RFCOMM channel establishment.
 *  - Modem status mapping.
 *  - What the baud rate really controls.
 *  - Where the encryption state comes from.
 *  - The interface to bthport.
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

#define BM_POOL_TAG 0x6d6d7462u   /* 'btmm' */
#define BM_MAX_PORTS 4
#define BM_MAX_BUFFER 512

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\BTHMS_RFCOMM";
static const WCHAR g_ValuePortName[] = L"PortName";
static const WCHAR g_SerialCommKey[] = L"SERIALCOMM";
static const WCHAR g_ValueEncrypted[] = L"Encrypted";

/* The RS-232 control lines that have an RFCOMM equivalent. */
typedef struct _BM_MODEM_LINES {
    BOOLEAN Dtr;
    BOOLEAN Rts;
    BOOLEAN Cts;
    BOOLEAN Dsr;
    BOOLEAN Dcd;
} BM_MODEM_LINES, *PBM_MODEM_LINES;

/* One Bluetooth serial port. */
typedef struct _BM_PORT {
    ULONG           PortIndex;
    WCHAR           PortName[16];       /* "COM5" as the system knows it */
    ULONG           BaudRate;           /* accepted, never used */
    BM_MODEM_LINES  Lines;
    UCHAR           Buffer[BM_MAX_BUFFER];
    ULONG           Buffered;
    ULONG           BytesIn;
    ULONG           BytesOut;
    BOOLEAN         Encrypted;
    BOOLEAN         Open;
} BM_PORT, *PBM_PORT;

typedef struct _BM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BM_PORT         Ports[BM_MAX_PORTS];
    ULONG           PortCount;
    ULONG           PortsPublished;
    ULONG           LineChanges;
    ULONG           BaudChangesAccepted;
    EX_RUNDOWN_REF  Rundown;
} BM_STATE, *PBM_STATE;

static BM_STATE g_Bm;

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

/*
 * Publishing the port into SERIALCOMM is what makes the rest of the system believe a serial port exists there; until
 * then the driver has a device nobody can open by name.
 * GAP: the SERIALCOMM registry write and the child device creation.
 */
static NTSTATUS
BmPublishPort(_Inout_ PBM_STATE State, _In_ PCWSTR PortName, _In_ BOOLEAN Encrypted,
              _Out_ PULONG PortIndex)
{
    KIRQL irql;
    PBM_PORT port;
    ULONG i;

    if (PortName == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= BM_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = State->PortCount;
    for (i = 0; i < 15 && PortName[i] != L'\0'; i++) {
        port->PortName[i] = PortName[i];
    }
    port->Encrypted = Encrypted;
    port->Open = TRUE;
    State->PortsPublished++;
    KeReleaseSpinLock(&State->Lock, irql);

    *PortIndex = port->PortIndex;
    (VOID)g_ValuePortName;
    (VOID)g_SerialCommKey;
    (VOID)g_ValueEncrypted;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Baud rate                                                         */
/* ------------------------------------------------------------------ */

/*
 * The baud rate is accepted and ignored, on purpose. A program that asks for 9600 must not be told no, because the
 * link rate is decided by Bluetooth and is far higher anyway; the number exists only because RS-232 had one.
 */
static NTSTATUS
BmSetBaudRate(_Inout_ PBM_STATE State, _In_ ULONG PortIndex, _In_ ULONG BaudRate)
{
    if (PortIndex >= State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (BaudRate < 300) {
        return STATUS_INVALID_PARAMETER;    /* absurd even for a real UART */
    }

    State->Ports[PortIndex].BaudRate = BaudRate;
    State->BaudChangesAccepted++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Modem lines                                                       */
/* ------------------------------------------------------------------ */

/*
 * DTR and RTS are host outputs; CTS, DSR and DCD are device outputs. RFCOMM carries them as modem status commands,
 * and losing one breaks flow control in a way the old program will report as a mysterious hang rather than an error.
 * GAP: the RFCOMM modem status exchange.
 */
static NTSTATUS
BmSetLines(_Inout_ PBM_STATE State, _In_ ULONG PortIndex, _In_ BOOLEAN Dtr, _In_ BOOLEAN Rts)
{
    if (PortIndex >= State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }

    State->Ports[PortIndex].Lines.Dtr = Dtr;
    State->Ports[PortIndex].Lines.Rts = Rts;
    State->LineChanges++;

    /* A device that does not assert CTS while we are ready to send is the classic flow-control stall. */
    State->Ports[PortIndex].Lines.Cts = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Data                                                              */
/* ------------------------------------------------------------------ */

static NTSTATUS
BmWrite(_Inout_ PBM_STATE State, _In_ ULONG PortIndex,
        _In_reads_(Length) const UCHAR *Data, _In_ ULONG Length)
{
    if (PortIndex >= State->PortCount || Data == NULL || Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Length > BM_MAX_BUFFER) {
        return STATUS_INSUFFICIENT_RESOURCES;   /* back-pressure, not truncation */
    }

    RtlCopyMemory(State->Ports[PortIndex].Buffer, Data, Length);
    State->Ports[PortIndex].Buffered = Length;
    State->Ports[PortIndex].BytesOut += Length;
    return STATUS_SUCCESS;
}

static NTSTATUS
BmRead(_Inout_ PBM_STATE State, _In_ ULONG PortIndex, _Out_writes_(Capacity) UCHAR *Data,
       _In_ ULONG Capacity, _Out_ PULONG Length)
{
    PBM_PORT port;

    if (PortIndex >= State->PortCount || Data == NULL || Capacity == 0 || Length == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    port = &State->Ports[PortIndex];
    if (port->Buffered == 0) {
        return STATUS_UNSUCCESSFUL;         /* nothing yet: the caller polls */
    }
    if (port->Buffered > Capacity) {
        return STATUS_INSUFFICIENT_RESOURCES;   /* never hand up a partial record */
    }

    RtlCopyMemory(Data, port->Buffer, port->Buffered);
    *Length = port->Buffered;
    port->BytesIn += port->Buffered;
    port->Buffered = 0;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING name;
    UCHAR data[16];
    ULONG portIndex = 0;
    ULONG readLength = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bm, sizeof(g_Bm));
    KeInitializeSpinLock(&g_Bm.Lock);
    ExInitializeRundownProtection(&g_Bm.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_SERIAL_PORT,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bm.Self = deviceObject;

    /* A GPS over an encrypted RFCOMM link, presenting itself as COM5. */
    (VOID)BmPublishPort(&g_Bm, L"COM5", TRUE, &portIndex);
    (VOID)BmSetBaudRate(&g_Bm, portIndex, 9600);
    (VOID)BmSetLines(&g_Bm, portIndex, TRUE, TRUE);

    RtlZeroMemory(data, sizeof(data));
    (VOID)BmWrite(&g_Bm, portIndex, data, sizeof(data));
    (VOID)BmRead(&g_Bm, portIndex, data, sizeof(data), &readLength);

    /* The serial port object and the RFCOMM channel are GAPs: the serial class and bthport headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BmPassThrough;
    return STATUS_SUCCESS;
}
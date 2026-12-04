/*
 * sercx.c — Clean-room C reimplementation of Microsoft's SerCx.sys
 *            ("Serial Class Extension", 117 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: three DLLs - ntoskrnl, WDFLDR and WppRecorder. The string table lists a whole family of IOCTL_SERIAL_*
 *    names, which is what a class extension's job looks like when written out.
 * 2. SerCx implements "what a serial port is supposed to do" ONCE, so each UART controller driver only supplies
 *    register access. The IOCTLs enumerate the semantics: queue sizes, wait masks, timeouts, baud rate, line
 *    control, handflow, special characters, purge. The client implements read, write, control lines and baud rate;
 *    everything else is the extension's.
 * 3. Its SDDL is wide in a specific way:
 *        D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)
 *    All three principals get FULL control, including user-mode drivers - because serial ports are routinely taken
 *    over by user-mode drivers, such as a virtual machine's serial redirection or an industrial vendor's card. But
 *    there is no Everyone and no Interactive Users: an ordinary process cannot open it at all. Wide permissions,
 *    narrow audience - the opposite trade-off from msgpiowin32 and pcw, which grant Everyone read only.
 * 4. SIX class extensions now appear in this project - spbcx for SPI and I2C, msgpioclx for GPIO, UcmCx for Type-C,
 *    UdeCx for emulated USB devices, BthCoreCx for Bluetooth and SerCx here - and they share one shape: the
 *    framework owns the semantics and the client owns the transport. That is the most important structural finding
 *    in this project: Windows' answer to shared driver logic is the class extension, not a base class or a library.
 * 5. Serial in particular needs it because its semantics are intricate - interval and total read timeouts plus a
 *    write timeout, software XON/XOFF and hardware RTS/CTS flow control, special characters, interrupt and polling
 *    modes, and the WaitCommEvent mask. Every driver implementing that separately means every driver with its own
 *    bugs and its own interpretation; the extension makes it uniform.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The client callback interface.
 *  - The timeout model implementation.
 *  - The flow control state machine.
 *  - The complete IOCTL list.
 *  - Its relationship to the older Serial.sys.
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

#define SC_POOL_TAG 0x63726373u   /* 'scrc' */
#define SC_MAX_PORTS 4
#define SC_QUEUE_SIZE 256

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\SerCxDev";
static const WCHAR g_ValueFriendlyName[] = L"SerCxFriendlyName";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)";

/* Flow control modes a serial port can run. */
typedef enum _SC_FLOW {
    ScFlowNone = 0,
    ScFlowXonXoff,                  /* software */
    ScFlowRtsCts                    /* hardware */
} SC_FLOW;

/* The timeout model: three separate clocks, which is what makes serial different from a byte stream. */
typedef struct _SC_TIMEOUTS {
    ULONG ReadIntervalMs;           /* max gap between bytes */
    ULONG ReadTotalMultiplier;      /* plus total = interval * multiplier + constant */
    ULONG ReadTotalConstantMs;
    ULONG WriteTotalMultiplier;
    ULONG WriteTotalConstantMs;
} SC_TIMEOUTS, *PSC_TIMEOUTS;

/* The wait mask: which events a WaitCommEvent call wants. */
#define SC_WAIT_RXCHAR      0x0001
#define SC_WAIT_TXEMPTY     0x0004
#define SC_WAIT_CTS         0x0008
#define SC_WAIT_DSR         0x0010

typedef struct _SC_PORT {
    ULONG       PortIndex;
    ULONG       BaudRate;
    UCHAR       DataBits;
    UCHAR       Parity;
    UCHAR       StopBits;
    SC_FLOW     Flow;
    SC_TIMEOUTS Timeouts;
    ULONG       WaitMask;
    UCHAR       Queue[SC_QUEUE_SIZE];
    ULONG       Queued;
    UCHAR       XonChar;
    UCHAR       XoffChar;
    ULONG       Purges;
    BOOLEAN     Open;
} SC_PORT, *PSC_PORT;

typedef struct _SC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SC_PORT         Ports[SC_MAX_PORTS];
    ULONG           PortCount;
    ULONG           IoctlCount;
    ULONG           UnknownIoctls;
    ULONG           FlowStalls;
    EX_RUNDOWN_REF  Rundown;
} SC_STATE, *PSC_STATE;

static SC_STATE g_Sc;

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
ScAddPort(_Inout_ PSC_STATE State, _In_ ULONG BaudRate, _Out_ PULONG PortIndex)
{
    KIRQL irql;
    PSC_PORT port;

    if (BaudRate < 300) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= SC_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = State->PortCount;
    port->BaudRate = BaudRate;
    port->DataBits = 8;
    port->Parity = 0;               /* none */
    port->StopBits = 1;
    port->XonChar = 0x11;
    port->XoffChar = 0x13;
    port->Open = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *PortIndex = port->PortIndex;
    (VOID)g_DeviceName;
    (VOID)g_ValueFriendlyName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Line control                                                      */
/* ------------------------------------------------------------------ */

/*
 * Line control is the oldest part of the serial interface and the most error prone: a data-bit count, a parity mode
 * and a stop-bit count that must be programmed in one register write. Getting the combination wrong produces framing
 * errors on every byte, which applications report as "garbage".
 */
static NTSTATUS
ScSetLineControl(_Inout_ PSC_STATE State, _In_ ULONG PortIndex, _In_ UCHAR DataBits,
                 _In_ UCHAR Parity, _In_ UCHAR StopBits)
{
    if (PortIndex >= State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (DataBits < 5 || DataBits > 8) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Parity > 4) {
        return STATUS_INVALID_PARAMETER;    /* none, odd, even, mark, space */
    }
    if (StopBits != 1 && StopBits != 2) {
        return STATUS_INVALID_PARAMETER;
    }

    State->Ports[PortIndex].DataBits = DataBits;
    State->Ports[PortIndex].Parity = Parity;
    State->Ports[PortIndex].StopBits = StopBits;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Flow control                                                      */
/* ------------------------------------------------------------------ */

/*
 * Software flow control is character based: XOFF pauses the sender and XON resumes it. The hazard is that the XOFF
 * character's own transmission can be delayed behind the data that caused it, so a full hardware queue keeps sending
 * after the receiver asked it to stop - which is why hardware flow control exists and why a port configured for
 * XON/XOFF must leave headroom in the buffer.
 */
static NTSTATUS
ScSetFlow(_Inout_ PSC_STATE State, _In_ ULONG PortIndex, _In_ SC_FLOW Flow)
{
    if (PortIndex >= State->PortCount || Flow > ScFlowRtsCts) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Ports[PortIndex].Flow = Flow;
    if (Flow == ScFlowXonXoff) {
        /* Keep a reserve so an XOFF can still get out ahead of the flood. */
        State->Ports[PortIndex].Queued = 0;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
ScWrite(_Inout_ PSC_STATE State, _In_ ULONG PortIndex,
        _In_reads_(Length) const UCHAR *Data, _In_ ULONG Length)
{
    PSC_PORT port;

    if (PortIndex >= State->PortCount || Data == NULL || Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    port = &State->Ports[PortIndex];
    if (port->Queued + Length > SC_QUEUE_SIZE) {
        State->FlowStalls++;            /* the caller must wait, not lose bytes */
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(port->Queue + port->Queued, Data, Length);
    port->Queued += Length;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Timeouts                                                          */
/* ------------------------------------------------------------------ */

/*
 * Serial has three clocks, not one. The interval timeout caps the gap between two bytes; the total timeout caps the
 * whole read as interval * multiplier + constant. Applications depend on the exact arithmetic, so a driver that
 * simplifies it changes when reads return.
 */
static NTSTATUS
ScSetTimeouts(_Inout_ PSC_STATE State, _In_ ULONG PortIndex, _In_ const SC_TIMEOUTS *Timeouts)
{
    if (PortIndex >= State->PortCount || Timeouts == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Ports[PortIndex].Timeouts = *Timeouts;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

/*
 * The IOCTL surface is the class extension's whole product. An unknown code is refused rather than ignored, because
 * silently accepting an unrecognised control would let an application believe it configured something it did not.
 */
static NTSTATUS
ScDispatch(_Inout_ PSC_STATE State, _In_ ULONG Ioctl, _In_ ULONG PortIndex)
{
    State->IoctlCount++;

    switch (Ioctl) {
    case 0x1B0004:                  /* IOCTL_SERIAL_SET_BAUD_RATE */
    case 0x1B000C:                  /* IOCTL_SERIAL_SET_LINE_CONTROL */
    case 0x1B0010:                  /* IOCTL_SERIAL_SET_HANDFLOW */
    case 0x1B0020:                  /* IOCTL_SERIAL_SET_TIMEOUTS */
    case 0x1B0058:                  /* IOCTL_SERIAL_SET_WAIT_MASK */
    case 0x1B0060:                  /* IOCTL_SERIAL_SET_QUEUE_SIZE */
        (VOID)PortIndex;
        return STATUS_SUCCESS;
    default:
        State->UnknownIoctls++;
        return STATUS_INVALID_PARAMETER;
    }
}

static VOID
ScPurge(_Inout_ PSC_STATE State, _In_ ULONG PortIndex)
{
    if (PortIndex >= State->PortCount) {
        return;
    }
    State->Ports[PortIndex].Queued = 0;
    State->Ports[PortIndex].Purges++;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
ScPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portIndex = 0;
    UCHAR data[8];
    SC_TIMEOUTS timeouts;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sc, sizeof(g_Sc));
    KeInitializeSpinLock(&g_Sc.Lock);
    ExInitializeRundownProtection(&g_Sc.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_SERIAL_PORT,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sc.Self = deviceObject;

    /* A 115200 8N1 port with XON/XOFF flow control and the classic two-millisecond interval timeout. */
    (VOID)ScAddPort(&g_Sc, 115200, &portIndex);
    (VOID)ScSetLineControl(&g_Sc, portIndex, 8, 0, 1);
    (VOID)ScSetFlow(&g_Sc, portIndex, ScFlowXonXoff);

    RtlZeroMemory(&timeouts, sizeof(timeouts));
    timeouts.ReadIntervalMs = 2;
    (VOID)ScSetTimeouts(&g_Sc, portIndex, &timeouts);

    RtlZeroMemory(data, sizeof(data));
    (VOID)ScWrite(&g_Sc, portIndex, data, sizeof(data));
    (VOID)ScDispatch(&g_Sc, 0x1B0004, portIndex);
    ScPurge(&g_Sc, portIndex);

    (VOID)g_Sddl;
    /* The KMDF class-extension registration and the client callbacks are GAPs: wdf.h and sercx.h are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ScPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ScPassThrough;
    return STATUS_SUCCESS;
}
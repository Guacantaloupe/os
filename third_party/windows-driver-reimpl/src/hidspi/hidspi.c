/*
 * hidspi.c — Clean-room C reimplementation of Microsoft's hidspi.sys
 *            ("SPI HID Miniport Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "SPI HID Miniport Driver"; three DLLs - ntoskrnl, WppRecorder and
 *    WDFLDR. Strings: "HIDSPI Device", \Device\RESOURCE_HUB\, and TELASSERT.
 * 2. This is the fifth HID transport in this project, after USB (hidusb), Bluetooth (hidbth),
 *    infrared (hidir, round 206) and I2C: SPI. HIDSPI is the specification Microsoft defined from
 *    Windows 8.1 for touch and sensor devices that sit on SPI because it is faster than I2C. HID
 *    itself is transport-independent, so a miniport is needed to carry reports over SPI frames.
 * 3. RESOURCE_HUB makes its fourth appearance, and the chain is now complete enough to draw:
 *        acpiex creates \Device\RESOURCE_HUB and grants UD
 *          msgpioclx  GPIO pins
 *          spbcx      SPB bus resources
 *          hidspi     SPI interrupt and reset pins       <- this driver
 *    HIDSPI needs GPIO for two things: the interrupt line that tells the host data is ready, and
 *    the reset line the protocol requires on power-up or error. Both are ACPI-declared GPIO
 *    resources, which is why a SPI HID driver has to reach the resource hub at all.
 * 4. The protocol detail worth stating: HIDSPI is a half-duplex FRAME protocol - each transfer is a
 *    two-byte header with a length and a command, then the payload, optionally with a CRC. The
 *    device signals readiness over the GPIO interrupt, and only then does the host read a frame.
 *    That is why the interrupt matters: polling a touch panel would burn CPU continuously.
 * 5. TELASSERT is the same kernel integrity assertion string seen in ksecdd.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The HIDSPI frame format in detail.
 *  - The reset sequence.
 *  - Clock and chip-select timing.
 *  - The interface to HIDCLASS.
 *  - Whether CRC is enabled.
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

#define HS_POOL_TAG 0x70736968u   /* 'hisp' */
#define HS_MAX_FRAME 256

/* Observed strings. */
static const WCHAR g_DeviceTag[] = L"HIDSPI Device";
static const WCHAR g_ResourceHub[] = L"\\Device\\RESOURCE_HUB\\";
static const WCHAR g_TelAssert[] = L"TELASSERT";

/* The HIDSPI frame commands. */
typedef enum _HS_COMMAND {
    HsCmdNone = 0,
    HsCmdReset,
    HsCmdGetDescriptor,
    HsCmdGetReport,
    HsCmdSetReport,
    HsCmdDataIn,
    HsCmdDataOut
} HS_COMMAND;

/* One frame: a two-byte header, a payload, and an optional CRC. */
typedef struct _HS_FRAME {
    UCHAR       LengthLow;
    UCHAR       CommandByte;
    UCHAR       Payload[HS_MAX_FRAME];
    ULONG       PayloadLength;
    ULONG       Crc;
    BOOLEAN     HasCrc;
} HS_FRAME, *PHS_FRAME;

/* The two GPIO lines this driver needs, both ACPI-declared resources. */
typedef struct _HS_LINES {
    ULONG       InterruptPin;
    ULONG       ResetPin;
    BOOLEAN     InterruptAcquired;
    BOOLEAN     ResetAcquired;
} HS_LINES, *PHS_LINES;

typedef struct _HS_DEVICE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    HS_LINES        Lines;
    ULONG           ClockHz;
    ULONG           FramesSent;
    ULONG           FramesReceived;
    ULONG           Resets;
    ULONG           CrcErrors;
    ULONG           Interrupts;
    BOOLEAN         DeviceReady;
    EX_RUNDOWN_REF  Rundown;
} HS_DEVICE, *PHS_DEVICE;

static HS_DEVICE g_Hs;

/* ------------------------------------------------------------------ */
/* GPIO lines                                                        */
/* ------------------------------------------------------------------ */

/*
 * Both lines come from the resource hub. The interrupt is what makes HIDSPI practical: without it
 * the host would have to poll a touch panel continuously.
 * GAP: the resource request and the GPIO configure calls.
 */
static NTSTATUS
HsAcquireLines(_Inout_ PHS_DEVICE State, _In_ ULONG InterruptPin, _In_ ULONG ResetPin)
{
    State->Lines.InterruptPin = InterruptPin;
    State->Lines.ResetPin = ResetPin;
    State->Lines.InterruptAcquired = TRUE;
    State->Lines.ResetAcquired = TRUE;

    (VOID)g_ResourceHub;
    (VOID)g_DeviceTag;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Frames                                                            */
/* ------------------------------------------------------------------ */

/*
 * Half duplex: one frame at a time, header first. A frame whose header length and payload length
 * disagree is dropped rather than parsed optimistically - a desynchronised frame would otherwise
 * be read as a plausible report.
 * GAP: the CRC polynomial and whether both sides use it.
 */
static NTSTATUS
HsBuildFrame(_Inout_ PHS_DEVICE State, _In_ HS_COMMAND Command,
             _In_reads_(PayloadLength) const UCHAR *Payload, _In_ ULONG PayloadLength,
             _Out_ PHS_FRAME Frame)
{
    if (Frame == NULL || PayloadLength > HS_MAX_FRAME) {
        return STATUS_INVALID_PARAMETER;
    }
    if (PayloadLength > 0 && Payload == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Frame, sizeof(*Frame));
    Frame->LengthLow = (UCHAR)(PayloadLength & 0xFF);
    Frame->CommandByte = (UCHAR)Command;
    Frame->PayloadLength = PayloadLength;
    if (PayloadLength > 0) {
        RtlCopyMemory(Frame->Payload, Payload, PayloadLength);
    }

    State->FramesSent++;
    (VOID)g_TelAssert;
    return STATUS_SUCCESS;
}

static NTSTATUS
HsParseFrame(_Inout_ PHS_DEVICE State, _In_ const HS_FRAME *Frame, _Out_ PUCHAR Command,
             _Out_ PULONG PayloadLength)
{
    if (Frame == NULL || Command == NULL || PayloadLength == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Frame->LengthLow != Frame->PayloadLength) {
        State->CrcErrors++;             /* header and payload disagree */
        return STATUS_UNSUCCESSFUL;
    }

    *Command = Frame->CommandByte;
    *PayloadLength = Frame->PayloadLength;
    State->FramesReceived++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Reset                                                             */
/* ------------------------------------------------------------------ */

/*
 * The reset line is part of the protocol, not an optional extra: after an error the host must be
 * able to return the device to a known state without power-cycling the machine.
 */
static NTSTATUS
HsReset(_Inout_ PHS_DEVICE State)
{
    if (!State->Lines.ResetAcquired) {
        return STATUS_UNSUCCESSFUL;
    }

    State->DeviceReady = FALSE;
    State->Resets++;
    /* GAP: assert the reset GPIO, hold it, release it, then re-read the descriptor. */
    State->DeviceReady = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Interrupt                                                         */
/* ------------------------------------------------------------------ */

/*
 * The interrupt only means "data available": no payload arrives with it. The host then reads one
 * frame. Treating the interrupt as carrying data is a common mistake with these devices.
 */
static NTSTATUS
HsInterrupt(_Inout_ PHS_DEVICE State)
{
    if (!State->Lines.InterruptAcquired || !State->DeviceReady) {
        return STATUS_UNSUCCESSFUL;
    }
    State->Interrupts++;
    return STATUS_SUCCESS;              /* the caller issues a read frame */
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    HS_FRAME frame;
    UCHAR descriptor[4];
    UCHAR command = 0;
    ULONG payloadLength = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hs, sizeof(g_Hs));
    KeInitializeSpinLock(&g_Hs.Lock);
    ExInitializeRundownProtection(&g_Hs.Rundown);
    g_Hs.ClockHz = 10000000;            /* 10 MHz is typical for HIDSPI */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KEYBOARD,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hs.Self = deviceObject;

    /* Reset, an interrupt pin, then a descriptor request and its reply. */
    (VOID)HsAcquireLines(&g_Hs, 12, 13);
    (VOID)HsReset(&g_Hs);
    (VOID)HsInterrupt(&g_Hs);

    RtlZeroMemory(descriptor, sizeof(descriptor));
    descriptor[0] = 1;
    (VOID)HsBuildFrame(&g_Hs, HsCmdGetDescriptor, descriptor, sizeof(descriptor), &frame);
    (VOID)HsParseFrame(&g_Hs, &frame, &command, &payloadLength);

    /* The KMDF registration and the HIDCLASS registration are GAPs: wdf.h and hidclass.h are not in
     * this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HsPassThrough;
    return STATUS_SUCCESS;
}
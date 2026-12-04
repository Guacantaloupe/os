/*
 * serial.c — Clean-room C reimplementation of Microsoft's serial.sys
 *             ("Serial Device Driver", 120 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Serial Device Driver"; three DLLs - ntoskrnl, HAL and WMILIB.
 * 2. This is the OLD answer to the same question SerCx (round 254) answers the new way. serial.sys implements every
 *    piece of serial semantics itself; SerCx moves that into a class extension so several controller drivers can
 *    share it. Both survive: serial.sys for standard 16550 UARTs, SerCx for the custom UARTs in modern SoCs. This is
 *    the second case in this project of an old driver being WRAPPED rather than replaced, after UrsCx under UcmCx.
 * 3. *PNP0501 and *PNP0502 are the ACPI compatible ids for a 16550-compatible UART, with the leading asterisk
 *    meaning "compatible" rather than an exact match, and MultiportDevice covers cards with four or eight ports.
 * 4. The FIFO strings matter more than they look. A 16550's FIFO is sixteen bytes, and that is the difference
 *    between an interrupt per byte and an interrupt per fourteen bytes. ForceFifoEnable exists as an escape hatch
 *    because the FIFO detect is unreliable on some parts - forcing it makes them faster, at the risk of losing bytes
 *    if the FIFO is genuinely broken. That is the seventh "bypass the broken check" switch in this project.
 * 5. SerialRelinquishPowerPolicy is unusual in a different way: it lets a device HAND OFF power policy to another
 *    component, which is the opposite direction from battc and pdc, where policy is centralised. A point-of-sale
 *    serial port driving a cash drawer is the reason - the drawer must not be powered down on a whim, so the policy
 *    belongs to the application's layer.
 * 6. serial.sys dates from Windows NT 3.1 and still runs on Windows 11 because the 16550 register interface has not
 *    changed in forty years and because serial semantics come from applications, not from hardware. Hardware
 *    interfaces outlive operating systems, and here the hardware standard is older than Windows itself.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full 16550 register set.
 *  - Interrupt and DPC handling.
 *  - FIFO depth negotiation.
 *  - Power state transitions.
 *  - Multiport addressing.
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

#define SL_POOL_TAG 0x69657273u   /* 'srei' */
#define SL_MAX_PORTS 4
#define SL_FIFO_DEPTH 16            /* the 16550's sixteen bytes */
#define SL_FIFO_TRIGGER 14          /* what the datasheet recommends */

/* Observed strings. */
static const WCHAR g_CompatibleId1[] = L"*PNP0501";
static const WCHAR g_CompatibleId2[] = L"*PNP0502";
static const WCHAR g_MultiportDevice[] = L"MultiportDevice";
static const WCHAR g_ValueForceFifo[] = L"ForceFifoEnable";
static const WCHAR g_ValueRxFifo[] = L"RxFIFO";
static const WCHAR g_ValueTxFifo[] = L"TxFIFO";
static const WCHAR g_ValueRelinquish[] = L"SerialRelinquishPowerPolicy";
static const WCHAR g_ValueEnablePm[] = L"EnablePowerManagement";
static const WCHAR g_ValueResourcesIndex[] = L"SerialIoResourcesIndex";

/* The 16550 register offsets, which have not changed since 1984. */
typedef enum _SL_REGISTER {
    SlRegData = 0,                  /* RBR / THR, depending on direction */
    SlRegInterruptEnable = 1,
    SlRegFifoControl = 2,
    SlRegLineControl = 3,
    SlRegModemControl = 4,
    SlRegLineStatus = 5,
    SlRegModemStatus = 6,
    SlRegScratch = 7
} SL_REGISTER;

/* Who owns power policy for this port. */
typedef enum _SL_POWER_OWNER {
    SlPowerOwnedByDriver = 0,
    SlPowerRelinquished          /* handed to whoever asked */
} SL_POWER_OWNER;

typedef struct _SL_PORT {
    ULONG           PortIndex;
    ULONG           IoBase;         /* port I/O, not MMIO: that is why HAL is imported */
    ULONG           BaudRate;
    UCHAR           LineControl;
    BOOLEAN         FifoEnabled;
    BOOLEAN         FifoForced;
    ULONG           RxFifoDepth;
    ULONG           TxFifoDepth;
    ULONG           Interrupts;
    ULONG           BytesReceived;
    SL_POWER_OWNER  PowerOwner;
    BOOLEAN         Multiport;
    BOOLEAN         Open;
} SL_PORT, *PSL_PORT;

typedef struct _SL_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SL_PORT         Ports[SL_MAX_PORTS];
    ULONG           PortCount;
    ULONG           FifoDetectFailures;
    ULONG           PowerRelinquishes;
    BOOLEAN         MultiportCard;
    EX_RUNDOWN_REF  Rundown;
} SL_STATE, *PSL_STATE;

static SL_STATE g_Sl;

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
SlAddPort(_Inout_ PSL_STATE State, _In_ ULONG IoBase, _In_ ULONG BaudRate, _Out_ PULONG PortIndex)
{
    KIRQL irql;
    PSL_PORT port;

    if (BaudRate < 300) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->PortCount >= SL_MAX_PORTS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = State->PortCount;
    port->IoBase = IoBase;
    port->BaudRate = BaudRate;
    port->LineControl = 0x03;       /* 8 data bits, no parity, one stop bit */
    port->Multiport = State->MultiportCard;
    port->Open = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *PortIndex = port->PortIndex;
    (VOID)g_CompatibleId1;
    (VOID)g_CompatibleId2;
    (VOID)g_ValueResourcesIndex;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* FIFO                                                              */
/* ------------------------------------------------------------------ */

/*
 * The FIFO is the difference between an interrupt per byte and an interrupt per fourteen bytes. When the detect says
 * there is no FIFO the driver may be wrong, so ForceFifoEnable overrides it - and that override is a real risk, because
 * if the FIFO truly is broken the bytes inside it are lost.
 */
static NTSTATUS
SlEnableFifo(_Inout_ PSL_STATE State, _In_ ULONG PortIndex, _In_ BOOLEAN Force)
{
    PSL_PORT port;

    if (PortIndex >= State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }
    port = &State->Ports[PortIndex];

    if (port->FifoForced) {
        return STATUS_SUCCESS;      /* already decided */
    }

    /* GAP: read the FIFO control register and decide whether the bit took. */
    if (!port->FifoEnabled) {
        State->FifoDetectFailures++;
        if (Force) {
            port->FifoEnabled = TRUE;
            port->FifoForced = TRUE;
        } else {
            return STATUS_UNSUCCESSFUL;   /* run without a FIFO rather than risk losing bytes */
        }
    }

    port->RxFifoDepth = SL_FIFO_DEPTH;
    port->TxFifoDepth = SL_FIFO_DEPTH;
    (VOID)g_ValueForceFifo;
    (VOID)g_ValueRxFifo;
    (VOID)g_ValueTxFifo;
    (VOID)SL_FIFO_TRIGGER;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Line control and I/O                                              */
/* ------------------------------------------------------------------ */

/*
 * The line control register packs the data bit count, the parity mode and the stop bit count into one byte. A wrong
 * combination does not fail - it produces framing errors on every byte, which the application reports as garbage.
 */
static NTSTATUS
SlSetLineControl(_Inout_ PSL_STATE State, _In_ ULONG PortIndex, _In_ UCHAR DataBits,
                 _In_ UCHAR Parity, _In_ UCHAR StopBits)
{
    UCHAR lcr;

    if (PortIndex >= State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (DataBits < 5 || DataBits > 8 || Parity > 4 || (StopBits != 1 && StopBits != 2)) {
        return STATUS_INVALID_PARAMETER;
    }

    lcr = (UCHAR)((DataBits - 5) & 0x03);
    lcr |= (UCHAR)((Parity & 0x07) << 3);
    if (StopBits == 2) {
        lcr |= 0x04;
    }
    State->Ports[PortIndex].LineControl = lcr;
    return STATUS_SUCCESS;
}

/*
 * Port I/O through HAL, not MMIO: a 16550 lives in the x86 I/O space, which is exactly why this driver imports HAL and
 * why it is not portable to architectures without port I/O in the same way.
 * GAP: READ_PORT_UCHAR / WRITE_PORT_UCHAR on the base address plus register offset.
 */
static NTSTATUS
SlWriteByte(_Inout_ PSL_STATE State, _In_ ULONG PortIndex, _In_ UCHAR Byte)
{
    if (PortIndex >= State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }
    (VOID)SlRegData;
    (VOID)State->Ports[PortIndex].IoBase;
    (VOID)Byte;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power policy                                                      */
/* ------------------------------------------------------------------ */

/*
 * Handing power policy away is the opposite direction from every other power driver here: instead of centralising,
 * this lets another component decide, because a serial port driving a cash drawer must not be powered down by a
 * policy that does not know about the drawer.
 */
static NTSTATUS
SlRelinquishPowerPolicy(_Inout_ PSL_STATE State, _In_ ULONG PortIndex)
{
    if (PortIndex >= State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Ports[PortIndex].PowerOwner = SlPowerRelinquished;
    State->PowerRelinquishes++;
    (VOID)g_ValueRelinquish;
    (VOID)g_ValueEnablePm;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SlPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sl, sizeof(g_Sl));
    KeInitializeSpinLock(&g_Sl.Lock);
    ExInitializeRundownProtection(&g_Sl.Rundown);
    g_Sl.MultiportCard = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_SERIAL_PORT,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sl.Self = deviceObject;

    /* Two ports on an eight-port card at 0x3F8 and 0x2F8: the classic COM1 and COM2 addresses. */
    (VOID)SlAddPort(&g_Sl, 0x3F8, 115200, &portIndex);
    (VOID)SlEnableFifo(&g_Sl, portIndex, TRUE);
    (VOID)SlSetLineControl(&g_Sl, portIndex, 8, 0, 1);
    (VOID)SlAddPort(&g_Sl, 0x2F8, 9600, &portIndex);
    (VOID)SlWriteByte(&g_Sl, 0, 0x41);
    (VOID)SlRelinquishPowerPolicy(&g_Sl, 0);

    (VOID)g_MultiportDevice;
    /* The WMI registration is a GAP: wmilib.h is not in this header set, so it is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SlPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SlPassThrough;
    return STATUS_SUCCESS;
}
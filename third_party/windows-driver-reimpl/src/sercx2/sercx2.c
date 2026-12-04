/*
 * sercx2.c — Clean-room C reimplementation of Microsoft's SerCx2.sys
 *              ("Serial Class Extension V2", 213 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Serial Class Extension V2"; three DLLs - ntoskrnl, WDFLDR and WppRecorder. Strings include
 *    \Device\RESOURCE_HUB, TxPioThreshold and SerCxFriendlyName.
 * 2. A KMDF class extension is how Microsoft factors the logic shared by a class of devices out of the vendor's driver, leaving the
 *    vendor to write only what is different about the hardware. SerCx2 is the second generation and coexists with SerCx 1.0 because
 *    drivers were already written against the first - the third "two generations side by side" case here, after serial.sys versus SerCx
 *    and NdisCap versus PktMon.
 * 3. The RESOURCE_HUB strings make this the SEVENTH consumer of the resource authorisation chain in this project, after msgpioclx, spbcx,
 *    hidspi, sdbus, qWave and rhproxy. It makes sense for a serial port: a modern UART is described by ACPI, and the registers, interrupt
 *    and GPIO it needs must be granted rather than assumed. So the vendor writes the UART access and SerCx2 obtains the resources.
 * 4. TxPioThreshold is the string that explains the architecture. A UART can send by programmed I/O, one byte at a time by the CPU, or by
 *    DMA, letting an engine move the bytes - and DMA has startup cost that a short transfer cannot amortise. The threshold is where the
 *    driver stops using the CPU and starts using the engine. Adaptive policy, like storqosflt choosing a path by latency target. That it is
 *    Tx-specific says receive and transmit differ in shape: receive tends to be byte-by-byte into small buffers.
 * 5. SerCxFriendlyName keeps the FIRST generation's prefix, which is the small proof that the two generations share device properties for
 *    compatibility. And %0*I64x is a format string for a zero-padded, width-parameterised 64-bit hex value, which is how instance ids and
 *    port names get built.
 * 6. The generational difference is worth stating as an observation. SerCx 1.0 provides the framework - queues, basic state machine - and
 *    leaves data transfer to the driver. SerCx2 takes over transfer as well, in both PIO and DMA form, so the vendor driver only supplies
 *    primitives like read a byte, write a byte, set the baud rate. The extension grew thicker and the vendor driver grew thinner. And
 *    TxPioThreshold can only exist in the second generation, because only then does the extension own the transfer decision.
 * 7. Why a resource hub at all? Because resources are exclusive: one GPIO pin, one interrupt line, one owner. Without arbitration two
 *    drivers could each believe they own the same pin and destroy each other. So the hub arbitrates at ALLOCATION time and hands resources
 *    only to authorised clients, which is stronger than the shared-controller serialisation in i8042prt and ataport - those lock at use
 *    time, this one prevents the conflict from existing.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full class extension interface.
 *  - The PIO/DMA switch.
 *  - The resource acquisition flow.
 *  - The vendor boundary.
 *  - The power state machine.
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

#define SX_POOL_TAG 0x32786373u   /* 'scx2' */
#define SX_MAX_PORTS 4
#define SX_DEFAULT_TX_PIO_THRESHOLD 32

/* Observed strings. */
static const WCHAR g_ResourceHub[] = L"\\Device\\RESOURCE_HUB";
static const WCHAR g_ResourceHubPrefix[] = L"\\Device\\RESOURCE_HUB\\";
static const WCHAR g_DeviceName[] = L"\\Device\\SerCx2Dev";
static const WCHAR g_ValueTxPioThreshold[] = L"TxPioThreshold";
static const WCHAR g_PropertyFriendlyName[] = L"SerCxFriendlyName";
static const WCHAR g_ClientRole[] = L"CLIENT";
static const WCHAR g_IdFormat[] = L"%0*I64x";

/* How a transfer will be performed, which is decided by size. */
typedef enum _SX_TRANSFER {
    SxTransferPio = 0,              /* the CPU moves the bytes */
    SxTransferDma                   /* an engine moves them */
} SX_TRANSFER;

typedef struct _SX_PORT {
    ULONG           PortIndex;
    ULONG           BaudRate;
    ULONG           TxPioThreshold;
    ULONG           TxBytes;
    ULONG           RxBytes;
    ULONG           PioTransfers;
    ULONG           DmaTransfers;
    ULONG           ResourceGrants;
    BOOLEAN         ResourcesAcquired;
    BOOLEAN         Powered;
    WCHAR           FriendlyName[32];
} SX_PORT, *PSX_PORT;

typedef struct _SX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SX_PORT         Ports[SX_MAX_PORTS];
    ULONG           PortCount;
    ULONG           HubOpenFailures;
    ULONG           InterruptGranted;
    BOOLEAN         HubConnected;
    EX_RUNDOWN_REF  Rundown;
} SX_STATE, *PSX_STATE;

static SX_STATE g_Sx;

/* ------------------------------------------------------------------ */
/* Resources                                                         */
/* ------------------------------------------------------------------ */

/*
 * A UART described by ACPI needs its registers, its interrupt and often a GPIO before it can run a single byte, and none of those may
 * simply be assumed - the resource hub grants them to authorised clients, so one pin has exactly one owner.
 * GAP: the resource hub protocol and the ACPI resource descriptors.
 */
static NTSTATUS
SxAcquireResources(_Inout_ PSX_STATE State, _In_ ULONG PortIndex, _In_ BOOLEAN Authorised,
                   _In_ BOOLEAN InterruptPresent, _In_ BOOLEAN RegistersPresent)
{
    ULONG i;

    if (!State->HubConnected) {
        State->HubOpenFailures++;
        return STATUS_UNSUCCESSFUL;
    }
    if (!Authorised) {
        /* Only a client granted UD may ask the hub for anything. */
        State->HubOpenFailures++;
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->PortCount; i++) {
        PSX_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        if (!RegistersPresent) {
            return STATUS_UNSUCCESSFUL;     /* no register window: nothing can be done */
        }
        port->ResourceGrants++;
        if (InterruptPresent) {
            State->InterruptGranted++;
        }
        port->ResourcesAcquired = TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Transfer                                                          */
/* ------------------------------------------------------------------ */

/*
 * The threshold decides. A short transmit is cheaper by programmed I/O because starting a DMA engine costs more than moving a handful
 * of bytes; a long one is cheaper by DMA because the engine does not occupy the CPU. Note this is Tx-specific: receive rarely looks like
 * this.
 */
static NTSTATUS
SxTransmit(_Inout_ PSX_STATE State, _In_ ULONG PortIndex, _In_ ULONG Length,
           _Out_ SX_TRANSFER* Method)
{
    ULONG i;

    *Method = SxTransferPio;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->PortCount; i++) {
        PSX_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        if (!port->ResourcesAcquired || !port->Powered) {
            return STATUS_UNSUCCESSFUL;
        }

        if (Length <= port->TxPioThreshold) {
            *Method = SxTransferPio;
            port->PioTransfers++;
        } else {
            *Method = SxTransferDma;
            port->DmaTransfers++;
        }
        port->TxBytes += Length;
        (VOID)g_ValueTxPioThreshold;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
SxReceive(_Inout_ PSX_STATE State, _In_ ULONG PortIndex, _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        PSX_PORT port = &State->Ports[i];

        if (port->PortIndex != PortIndex) {
            continue;
        }
        if (!port->ResourcesAcquired || !port->Powered) {
            return STATUS_UNSUCCESSFUL;
        }
        port->RxBytes += Length;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
SxAddPort(_Inout_ PSX_STATE State, _In_ ULONG BaudRate, _In_ ULONG TxPioThreshold,
          _Out_ PULONG PortIndex)
{
    KIRQL irql;
    PSX_PORT port;

    if (BaudRate == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= SX_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = State->PortCount;
    port->BaudRate = BaudRate;
    port->TxPioThreshold = (TxPioThreshold == 0) ? SX_DEFAULT_TX_PIO_THRESHOLD : TxPioThreshold;
    port->Powered = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *PortIndex = port->PortIndex;
    (VOID)g_DeviceName;
    (VOID)g_ResourceHub;
    (VOID)g_ResourceHubPrefix;
    (VOID)g_ClientRole;
    (VOID)g_IdFormat;
    (VOID)g_PropertyFriendlyName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    SX_TRANSFER method = SxTransferPio;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sx, sizeof(g_Sx));
    KeInitializeSpinLock(&g_Sx.Lock);
    ExInitializeRundownProtection(&g_Sx.Rundown);
    g_Sx.HubConnected = TRUE;           /* GAP: opening \Device\RESOURCE_HUB */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_SERIAL_PORT,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sx.Self = deviceObject;

    /* A 115200 baud port with a 32-byte threshold: resources granted, a short send by PIO, a long one by DMA. */
    (VOID)SxAddPort(&g_Sx, 115200, SX_DEFAULT_TX_PIO_THRESHOLD, &portIndex);
    (VOID)SxAcquireResources(&g_Sx, portIndex, TRUE, TRUE, TRUE);
    (VOID)SxTransmit(&g_Sx, portIndex, 16, &method);     /* PIO: 16 <= 32 */
    (VOID)SxTransmit(&g_Sx, portIndex, 4096, &method);   /* DMA */
    (VOID)SxReceive(&g_Sx, portIndex, 8);

    /* The class extension registration, the resource hub protocol and the ACPI descriptors are GAPs: wdf.h and the resource headers are
     * not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SxPassThrough;
    return STATUS_SUCCESS;
}
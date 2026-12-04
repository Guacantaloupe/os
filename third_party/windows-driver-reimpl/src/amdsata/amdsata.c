/*
 * amdsata.c — Clean-room C reimplementation of AMD's amdsata.sys
 *              ("AHCI 1.3 Device Driver", 1.1.3.277)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "AHCI 1.3 Device Driver"; vendor Advanced Micro Devices; version
 *    1.1.3.277 with an NT build stamp (NT.150223-1854, i.e. February 2015); two DLLs -
 *    storport and ntoskrnl. The string table holds only the version resource.
 * 2. AHCI is Intel's standard for driving SATA controllers through MEMORY-MAPPED registers
 *    rather than ATA's port I/O. The structures are the HBA (one set of MMIO registers), up
 *    to 32 ports, a command list in memory whose entries point at Command Tables containing
 *    the command FIS and the PRDT that describes the data buffers, and FISs exchanged with the
 *    device. In one sentence: AHCI replaces PIO over port I/O with DMA over shared memory.
 * 3. The contrast with the ATA stack already built in this project is the interesting part.
 *    pciidex -> ataport -> atapi is the OLD world: port I/O through the HAL, command registers,
 *    PIO and simple DMA. amdsata is a StorPort miniport speaking AHCI: pure MMIO, commands
 *    built in memory, one register write to notify the hardware. Same physical interface, ten
 *    years of architectural drift.
 * 4. The empty string table follows from AHCI being a standard: port count and capabilities
 *    come from the HBA's CAP register and device types from IDENTIFY data, so the driver has
 *    nothing to configure. percsas3i and megasas2i look the same for the same reason - it is
 *    the signature of a pure miniport.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The AMD-specific register and workspace differences.
 *  - NCQ queue depth and FIS construction.
 *  - Hot-plug handling.
 *  - Power states (partial and slumber).
 *  - The exact StorPort interface version.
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

#define AS_POOL_TAG 0x61736461u   /* 'adsa' */
#define AS_MAX_PORTS 4            /* the code handles more; four is enough here */
#define AS_MAX_COMMANDS 32        /* NCQ queue depth */

/* HBA register offsets that matter for this skeleton. */
#define AS_REG_CAP   0x00         /* host capabilities */
#define AS_REG_GHC   0x04         /* global host control: AHCI enable, reset */
#define AS_REG_IS    0x08         /* interrupt status */
#define AS_REG_PI    0x0C         /* ports implemented */
#define AS_PORT_BASE 0x100        /* port registers start here */
#define AS_PORT_STRIDE 0x80

/* Port register offsets relative to a port base. */
#define AS_PX_CLB    0x00         /* command list base (low) */
#define AS_PX_CLBU   0x04
#define AS_PX_FB     0x08         /* FIS base */
#define AS_PX_FBU    0x0C
#define AS_PX_IS     0x10         /* port interrupt status */
#define AS_PX_CI     0x38         /* command issue: writing a bit starts a command */
#define AS_PX_SSTS   0x28         /* scrub/status: device presence */

/* Port interrupt status bits, each naming a FIS the device sent. */
#define AS_PX_IS_DHRS 0x00000001u /* D2H Register FIS: command completed */
#define AS_PX_IS_PSS  0x00000002u /* PIO Setup FIS */
#define AS_PX_IS_DSS  0x00000004u /* DMA Setup FIS */
#define AS_PX_IS_SDBS 0x00000008u /* Set Device Bits: NCQ completion */
#define AS_PX_IS_PRCS 0x00040000u /* PhyRdy change: hot plug */

/* A command in the list. The real structure has more fields; these are the ones the
 * skeleton needs. */
typedef struct _AS_COMMAND {
    ULONG   SlotIndex;              /* which command list entry */
    ULONG   FisType;                /* 0x27 = H2D Register, 0x25 = H2D Register, etc. */
    ULONG   LbaLow;
    ULONG   LbaHigh;
    ULONG   SectorCount;
    ULONG64 BufferPhysical;
    BOOLEAN InUse;
} AS_COMMAND, *PAS_COMMAND;

typedef struct _AS_PORT {
    ULONG       PortIndex;
    ULONG       CommandListBase;    /* PxCLB, as the driver programmed it */
    ULONG       FisBase;            /* PxFB */
    AS_COMMAND  Commands[AS_MAX_COMMANDS];
    ULONG       IssuedSlots;        /* the PxCI bitmap, as a counter here */
    ULONG       CompletedCount;
    BOOLEAN     DevicePresent;
} AS_PORT, *PAS_PORT;

typedef struct _AS_ADAPTER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ULONG           Capabilities;   /* CAP */
    ULONG           PortsImplemented;   /* PI */
    ULONG           InterruptStatus;    /* IS */
    AS_PORT         Ports[AS_MAX_PORTS];
    ULONG           PortCount;
    ULONG           NcqDepth;
    ULONG           Interrupts;
    BOOLEAN         AhciEnabled;
    EX_RUNDOWN_REF  Rundown;
} AS_ADAPTER, *PAS_ADAPTER;

static AS_ADAPTER g_As;

/* ------------------------------------------------------------------ */
/* Initialisation                                                    */
/* ------------------------------------------------------------------ */

/*
 * The capability register tells the driver how many ports and how deep the command queue is.
 * Nothing is configured because nothing needs configuring: AHCI describes itself.
 * GAP: the AMD-specific workspace the real driver also allocates.
 */
static NTSTATUS
AsHwInitialize(_Inout_ PAS_ADAPTER State)
{
    /* CAP bits 0..4 hold the number of ports minus one; bit 8 says NCQ is supported. */
    State->PortCount = (State->Capabilities & 0x1F) + 1;
    if (State->PortCount > AS_MAX_PORTS) {
        State->PortCount = AS_MAX_PORTS;
    }
    State->NcqDepth = ((State->Capabilities & 0x0F000000u) >> 24) + 1;

    /* GHC.AE must be set before any port register is touched. */
    State->AhciEnabled = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS
AsPortInit(_Inout_ PAS_ADAPTER State, _In_ ULONG PortIndex, _In_ BOOLEAN DevicePresent)
{
    KIRQL irql;
    PAS_PORT port;

    if (PortIndex >= State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    port = &State->Ports[PortIndex];
    RtlZeroMemory(port, sizeof(*port));
    port->PortIndex = PortIndex;
    port->DevicePresent = DevicePresent;
    /* GAP: allocate and program the command list and FIS receive area. */
    port->CommandListBase = 0;
    port->FisBase = 0;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Command submission                                                */
/* ------------------------------------------------------------------ */

/*
 * Submitting a command means building a command table in memory and then setting one bit in
 * PxCI. The hardware fetches it by DMA - the driver never moves the data itself.
 * GAP: the command table layout and the PRDT.
 */
static NTSTATUS
AsSubmitCommand(_Inout_ PAS_ADAPTER State, _In_ ULONG PortIndex, _In_ ULONG Lba,
                _In_ ULONG SectorCount, _In_ ULONG64 BufferPhysical, _Out_ PULONG SlotIndex)
{
    PAS_PORT port;
    PAS_COMMAND command;
    ULONG slot = 0;
    KIRQL irql;

    if (PortIndex >= State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }
    port = &State->Ports[PortIndex];
    if (!port->DevicePresent) {
        return STATUS_UNSUCCESSFUL;         /* no device on this port */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    for (slot = 0; slot < AS_MAX_COMMANDS; slot++) {
        if (!port->Commands[slot].InUse) {
            break;
        }
    }
    if (slot >= AS_MAX_COMMANDS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;   /* queue full */
    }
    command = &port->Commands[slot];
    RtlZeroMemory(command, sizeof(*command));
    command->SlotIndex = slot;
    command->LbaLow = Lba;
    command->SectorCount = SectorCount;
    command->BufferPhysical = BufferPhysical;
    command->InUse = TRUE;
    port->IssuedSlots++;
    KeReleaseSpinLock(&State->Lock, irql);

    /* GAP: write the command table, then set (1 << slot) in PxCI. */
    *SlotIndex = slot;
    (VOID)AS_PX_CI;
    (VOID)AS_PORT_BASE;
    (VOID)AS_PORT_STRIDE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Interrupt                                                         */
/* ------------------------------------------------------------------ */

/*
 * The port interrupt status register names which FIS arrived, and each kind means something
 * different: D2H means a plain command finished, Set Device Bits means an NCQ command
 * finished, DMA Setup needs the DMA engine re-armed, and a PhyRdy change is a hot plug. A
 * handler that treats them all as "done" loses NCQ completions entirely.
 * GAP: acknowledging order and the per-FIS work.
 */
static ULONG
AsInterrupt(_Inout_ PAS_ADAPTER State, _In_ ULONG PortIndex, _In_ ULONG PortInterruptStatus)
{
    PAS_PORT port;
    ULONG completed = 0;
    ULONG i;

    if (PortIndex >= State->PortCount) {
        return 0;
    }
    port = &State->Ports[PortIndex];
    State->Interrupts++;

    if ((PortInterruptStatus & AS_PX_IS_DHRS) != 0) {
        completed++;                        /* one plain command finished */
    }
    if ((PortInterruptStatus & AS_PX_IS_SDBS) != 0) {
        completed++;                        /* an NCQ command finished */
    }
    if ((PortInterruptStatus & AS_PX_IS_PRCS) != 0) {
        port->DevicePresent = !port->DevicePresent;     /* hot plug */
    }

    /* Retire the commands that completed, oldest first. */
    for (i = 0; i < AS_MAX_COMMANDS && completed > 0; i++) {
        if (port->Commands[i].InUse) {
            port->Commands[i].InUse = FALSE;
            port->CompletedCount++;
            completed--;
        }
    }

    (VOID)AS_REG_IS;
    (VOID)AS_REG_PI;
    (VOID)AS_PX_SSTS;
    return completed;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG slot = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_As, sizeof(g_As));
    KeInitializeSpinLock(&g_As.Lock);
    ExInitializeRundownProtection(&g_As.Rundown);

    /* A four-port AHCI controller with a 32-deep NCQ queue, as CAP would report. */
    g_As.Capabilities = 0x1F000003u;
    g_As.PortsImplemented = 0x0F;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_As.Self = deviceObject;

    (VOID)AsHwInitialize(&g_As);
    (VOID)AsPortInit(&g_As, 0, TRUE);
    (VOID)AsSubmitCommand(&g_As, 0, 1024, 8, 0xFFFF0000ULL, &slot);
    (VOID)AsInterrupt(&g_As, 0, AS_PX_IS_DHRS);

    (VOID)AS_REG_CAP;
    (VOID)AS_REG_GHC;
    (VOID)AS_PX_CLB;
    (VOID)AS_PX_FB;
    /* StorPort miniport registration is a GAP: storport.h is not in this header set, so it is
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AsPassThrough;
    return STATUS_SUCCESS;
}
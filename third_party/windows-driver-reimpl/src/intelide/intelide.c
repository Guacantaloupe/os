/*
 * intelide.c — Clean-room C reimplementation of Microsoft's intelide.sys
 *              ("Intel PCI IDE Driver" 10.0.26100.9974)
 *
 * Methodology: symbol-first (Microsoft public PDB) + import table.
 * No Microsoft source or decompiler output used.
 * Evidence: ../../analysis/pciide_analysis.md
 *
 * What the driver is: the **PciIdeX miniport** for Intel IDE controllers — the
 * sibling of pciide.sys, but with two extra PCIIDEX.SYS entry points because it
 * programs controller timing registers itself:
 *
 *     PciIdeXGetBusData       - read PCI configuration data
 *     PciIdeXSetBusData       - program the timing registers (not in pciide.sys)
 *     PciIdexGetBusLocation   - locate the controller on its bus
 *     PciIdeXInitialize       - register the miniport callback set
 *
 * and the PDB gives exactly six real functions:
 *
 *     DriverEntry                       0x1020
 *     GenericIdeChannelEnabled          0x1050
 *     GenericIdeGetControllerProperties 0x1130
 *     GenericIdeUdmaModesSupported      0x12b0
 *     GenericIdeUseDma                  0x1300
 *     (the rest is GS/CFG/memset support code)
 *
 * So the whole observable contract is a four-callback table handed to
 * PciIdeXInitialize.
 *
 * Documented gaps (marked inline):
 *  - The PciIdeX interface structure layout (no pciidex.h in the shipped DDK
 *    headers; declared locally here).
 *  - The PCI configuration offsets read inside GetControllerProperties
 *    (revision 0x08, programming interface 0x09, BARs 0x10/0x14, ...).
 *  - The UDMA mode table and the purpose of the _isa_info / _uma_functions
 *    globals.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif

/* ------------------------------------------------------------------ */
/* PciIdeX miniport interface (declared locally)                       */
/* ------------------------------------------------------------------ */

typedef struct _PCIIDE_CONTROLLER {
    ULONG   BusNumber;
    ULONG   SlotNumber;
    ULONG   Reserved08;
    ULONG   Reserved0c;
    PVOID   DriverContext;
} PCIIDE_CONTROLLER, *PPCIIDE_CONTROLLER;

typedef struct _PCIIDE_CHANNEL_PROPERTIES {
    ULONG   CommandBlockBase;       /* BAR-derived command block */
    ULONG   ControlBlockBase;       /* BAR-derived control block */
    ULONG   Flags;
    ULONG   MaxTransferSectors;
    UCHAR   CurrentMode;            /* PIO / MDMA / UDMA */
    UCHAR   Reserved15[3];
} PCIIDE_CHANNEL_PROPERTIES, *PPCIIDE_CHANNEL_PROPERTIES;

/* The four callbacks the PDB names. Signatures are reconstructed from the way
 * the miniport interface is consumed by pciidex.sys (channel is 0 = primary,
 * 1 = secondary). */
typedef struct _PCIIDE_MINIPORT {
    USHORT  Size;
    USHORT  Version;
    BOOLEAN (NTAPI *ChannelEnabled)(_In_ PPCIIDE_CONTROLLER Controller, _In_ ULONG Channel);
    VOID    (NTAPI *GetControllerProperties)(_In_ PPCIIDE_CONTROLLER Controller,
                                             _In_ ULONG Channel,
                                             _Out_ PPCIIDE_CHANNEL_PROPERTIES Properties);
    ULONG   (NTAPI *UdmaModesSupported)(_In_ PPCIIDE_CONTROLLER Controller, _In_ ULONG Channel);
    BOOLEAN (NTAPI *UseDma)(_In_ PPCIIDE_CONTROLLER Controller, _In_ ULONG Channel);
} PCIIDE_MINIPORT, *PPCIIDE_MINIPORT;

/* PCIIDEX.SYS exports (not declared by the shipped DDK headers). */
NTKERNELAPI ULONG NTAPI PciIdeXSetBusData(_In_ PPCIIDE_CONTROLLER Controller,
                                          _In_ ULONG Offset,
                                          _In_ PVOID Buffer,
                                          _In_ ULONG Length);
NTKERNELAPI ULONG NTAPI PciIdexGetBusLocation(_In_ PPCIIDE_CONTROLLER Controller,
                                              _Out_ PULONG BusNumber,
                                              _Out_ PULONG SlotNumber);
NTKERNELAPI ULONG NTAPI PciIdeXGetBusData(_In_ PPCIIDE_CONTROLLER Controller,
                                          _In_ ULONG Offset,
                                          _Out_ PVOID Buffer,
                                          _In_ ULONG Length);
NTKERNELAPI NTSTATUS NTAPI PciIdeXInitialize(_In_ PDRIVER_OBJECT DriverObject,
                                             _In_ PUNICODE_STRING RegistryPath,
                                             _In_ PPCIIDE_MINIPORT Miniport);

/* ------------------------------------------------------------------ */
/* Callbacks                                                           */
/* ------------------------------------------------------------------ */

/* GenericIdeChannelEnabled (0x1050): a channel exists when its PCI programming
 * interface bit is set. GAP: the exact register/bit test is not recovered. */
static BOOLEAN NTAPI
GenericIdeChannelEnabled(_In_ PPCIIDE_CONTROLLER Controller, _In_ ULONG Channel)
{
    UCHAR programmingInterface = 0;

    if (Channel > 1) {
        return FALSE;
    }
    /* PCI config space byte 0x09 = programming interface; bit 0 = primary
     * channel implemented, bit 1 = secondary channel implemented. */
    (VOID)PciIdeXGetBusData(Controller, 0x09, &programmingInterface, sizeof(UCHAR));
    return (programmingInterface & (1u << Channel)) ? TRUE : FALSE;
}

/* GenericIdeGetControllerProperties (0x1130): derive the command/control block
 * bases and the transfer capabilities.
 * GAP: the BAR decoding and the timing tables are not recovered; the classic
 * "native vs compatibility mode" split is kept as the shape. */
static VOID NTAPI
GenericIdeGetControllerProperties(_In_ PPCIIDE_CONTROLLER Controller,
                                  _In_ ULONG Channel,
                                  _Out_ PPCIIDE_CHANNEL_PROPERTIES Properties)
{
    UCHAR programmingInterface = 0;
    ULONG bar0 = 0;
    ULONG bar1 = 0;

    RtlZeroMemory(Properties, sizeof(*Properties));

    (VOID)PciIdeXGetBusData(Controller, 0x09, &programmingInterface, sizeof(UCHAR));
    (VOID)PciIdeXGetBusData(Controller, 0x10, &bar0, sizeof(bar0));
    (VOID)PciIdeXGetBusData(Controller, 0x14, &bar1, sizeof(bar1));

    if ((programmingInterface & 0x80) != 0) {
        /* Native mode: BARs hold the command/control block bases. */
        Properties->CommandBlockBase = bar0 & 0xFFFFFFF0u;
        Properties->ControlBlockBase = bar1 & 0xFFFFFFF0u;
        Properties->Flags = 0x1;            /* native-capable */
    } else {
        /* Compatibility mode: fixed legacy I/O ports. */
        Properties->CommandBlockBase = (Channel == 0) ? 0x1F0u : 0x170u;
        Properties->ControlBlockBase = (Channel == 0) ? 0x3F6u : 0x376u;
        Properties->Flags = 0;
    }
    Properties->MaxTransferSectors = 0xFF;  /* GAP: from the controller's caps */
    Properties->CurrentMode = 0;            /* PIO until DMA is enabled */
}

/* GenericIdeUdmaModesSupported (0x12b0): UDMA mode bitmap.
 * GAP: the capability table is not recovered; the generic controller reports
 * the modes permitted by the PCI programming interface. */
static ULONG NTAPI
GenericIdeUdmaModesSupported(_In_ PPCIIDE_CONTROLLER Controller, _In_ ULONG Channel)
{
    UNREFERENCED_PARAMETER(Channel);
    UNREFERENCED_PARAMETER(Controller);
    return 0;                               /* no UDMA advertised by this shim */
}

/* GenericIdeUseDma (0x1300): whether the channel should run DMA. */
static BOOLEAN NTAPI
GenericIdeUseDma(_In_ PPCIIDE_CONTROLLER Controller, _In_ ULONG Channel)
{
    return (GenericIdeUdmaModesSupported(Controller, Channel) != 0) ? TRUE : FALSE;
}

/* The miniport table handed to PciIdeXInitialize. */
static PCIIDE_MINIPORT g_Miniport = {
    sizeof(PCIIDE_MINIPORT),
    1,
    GenericIdeChannelEnabled,
    GenericIdeGetControllerProperties,
    GenericIdeUdmaModesSupported,
    GenericIdeUseDma
};

/* DriverEntry (0x1020). */
NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    return PciIdeXInitialize(DriverObject, RegistryPath, &g_Miniport);
}

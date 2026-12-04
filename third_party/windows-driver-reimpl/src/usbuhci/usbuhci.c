/*
 * usbuhci.c — Clean-room C reimplementation of Microsoft's usbuhci.sys
 *             ("UHCI USB Miniport Driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "UHCI USB Miniport Driver"; only three DLLs are
 *    imported - ntoskrnl, HAL and USBPORT.SYS - and the string table is pure
 *    version boilerplate. This is the same shape as the already analysed
 *    usbohci.sys: both are miniports of the USBPORT port class, differing only
 *    in controller generation (UHCI = USB 1.1, OHCI = open HCI).
 * 2. Mechanism:
 *      USBPORT.SYS - the port class. The miniport supplies hardware
 *          abstraction only; enumeration, URBs, power and queueing belong to
 *          USBPORT.
 *      HAL!KeStallExecutionProcessor - a microsecond busy wait after a register
 *          write, because the controller needs settling time.
 *      ntoskrnl - miniport context and version checks.
 * 3. Skeleton-level. The .text size could not be read with objdump on this image
 *    (section table read failed); recorded as a tooling limitation, not guessed.
 *
 * Documented gaps (marked inline):
 *  - The USBPORT_DRIVER_OBJECT layout and callback set (reconstruction here).
 *  - UHCI register offsets (USBCMD, USBSTS, FRNUM, FRBASEADD, SOFMOD, PORTSC1/2).
 *  - Frame list and transfer-descriptor / queue-head scheduling.
 *  - The version branch thresholds.
 *  - The .text size.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define UH_POOL_TAG 0x63687555u   /* 'Uuhc' */

/*
 * USBPORT_DRIVER_OBJECT: RECONSTRUCTION. Only the fields this skeleton needs are
 * present; the real structure is larger and its layout is a gap.
 */
typedef struct _UH_DRIVER_OBJECT {
    ULONG   Version;
    ULONG   NumberOfCallbacks;
    PVOID   HcResetPort;
    PVOID   HcStartPort;
    PVOID   HcStopPort;
    PVOID   HcReadRegisters;
    PVOID   HcWriteRegisters;
    PVOID   HcInterruptService;
    PVOID   VendorIdList;
    PVOID   DeviceIdList;
    ULONG   Flags;
} UH_DRIVER_OBJECT, *PUH_DRIVER_OBJECT;

typedef NTSTATUS (NTAPI *PUSBPORT_REGISTER_USB_PORT_DRIVER)(_In_ PUH_DRIVER_OBJECT DriverObject,
                                                            _In_ PDRIVER_OBJECT WdmDriverObject,
                                                            _In_ PUNICODE_STRING RegistryPath);

/* UHCI register offsets: GAP, named so they can be filled from disassembly. */
#define UH_USBCMD      0x00
#define UH_USBSTS      0x02
#define UH_FRNUM       0x06
#define UH_PORTSC1     0x10

typedef struct _UH_CONTEXT {
    PVOID   Registers;              /* port I/O base or MMIO */
    ULONG   RegisterLength;
    ULONG   VersionMajor;
    ULONG   VersionMinor;
} UH_CONTEXT, *PUH_CONTEXT;

static UH_CONTEXT g_UhContext;
static UH_DRIVER_OBJECT g_UhDriverObject;

/* ------------------------------------------------------------------ */
/* Register access with settle delay                                  */
/* ------------------------------------------------------------------ */

/*
 * The HAL import exists for exactly this: a short busy wait between accesses.
 * UHCI is port-I/O mapped, so the access itself is through the port helpers that
 * the port class provides; only the timing lives here.
 * GAP: the real delay in microseconds.
 */
static VOID
UhRegisterDelay(VOID)
{
    KeStallExecutionProcessor(1);
}

static ULONG
UhReadRegister(_In_ ULONG Offset)
{
    if (g_UhContext.Registers == NULL) {
        return 0;
    }
    /* GAP: READ_PORT_USHORT / MMIO read, depending on how the port class mapped
     * the controller. */
    return *(volatile USHORT *)((PUCHAR)g_UhContext.Registers + Offset);
}

static VOID
UhWriteRegister(_In_ ULONG Offset, _In_ ULONG Value)
{
    if (g_UhContext.Registers == NULL) {
        return;
    }
    *(volatile USHORT *)((PUCHAR)g_UhContext.Registers + Offset) = (USHORT)Value;
    UhRegisterDelay();
}

/* ------------------------------------------------------------------ */
/* Miniport callbacks (shape only)                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS
UhHcResetPort(_In_ PVOID PortContext)
{
    UNREFERENCED_PARAMETER(PortContext);

    /* UHCI: set the port reset bit in PORTSC, wait, clear it. */
    /* GAP: the exact bit positions and the 50 ms reset timing. */
    UhWriteRegister(UH_PORTSC1, UhReadRegister(UH_PORTSC1));
    return STATUS_SUCCESS;
}

static NTSTATUS
UhHcStartPort(_In_ PVOID PortContext)
{
    UNREFERENCED_PARAMETER(PortContext);

    /* Enable the frame list and the controller run bit. */
    UhWriteRegister(UH_USBCMD, UhReadRegister(UH_USBCMD) | 0x0001);
    return STATUS_SUCCESS;
}

static NTSTATUS
UhHcStopPort(_In_ PVOID PortContext)
{
    UNREFERENCED_PARAMETER(PortContext);

    UhWriteRegister(UH_USBCMD, UhReadRegister(UH_USBCMD) & ~0x0001);
    return STATUS_SUCCESS;
}

static NTSTATUS
UhHcInterruptService(_In_ PVOID Context)
{
    ULONG statusBits;

    UNREFERENCED_PARAMETER(Context);

    statusBits = UhReadRegister(UH_USBSTS);
    if (statusBits == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    UhWriteRegister(UH_USBSTS, statusBits);      /* write-one-to-clear */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING routine;
    PUSBPORT_REGISTER_USB_PORT_DRIVER registerPortDriver;
    RTL_OSVERSIONINFOW version;
    NTSTATUS status;

    RtlZeroMemory(&g_UhContext, sizeof(g_UhContext));
    RtlZeroMemory(&g_UhDriverObject, sizeof(g_UhDriverObject));

    RtlZeroMemory(&version, sizeof(version));
    version.dwOSVersionInfoSize = sizeof(version);
    if (NT_SUCCESS(RtlGetVersion(&version))) {
        g_UhContext.VersionMajor = version.dwMajorVersion;
        g_UhContext.VersionMinor = version.dwMinorVersion;
    }

    /* Build the registration block; every field is a reconstruction (GAP). */
    g_UhDriverObject.Version = 1;
    g_UhDriverObject.NumberOfCallbacks = 6;
    g_UhDriverObject.HcResetPort = (PVOID)&UhHcResetPort;
    g_UhDriverObject.HcStartPort = (PVOID)&UhHcStartPort;
    g_UhDriverObject.HcStopPort = (PVOID)&UhHcStopPort;
    g_UhDriverObject.HcReadRegisters = (PVOID)&UhReadRegister;
    g_UhDriverObject.HcWriteRegisters = (PVOID)&UhWriteRegister;
    g_UhDriverObject.HcInterruptService = (PVOID)&UhHcInterruptService;

    RtlInitUnicodeString(&routine, L"USBPORT_RegisterUSBPortDriver");
    registerPortDriver = (PUSBPORT_REGISTER_USB_PORT_DRIVER)MmGetSystemRoutineAddress(&routine);
    if (registerPortDriver == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    status = registerPortDriver(&g_UhDriverObject, DriverObject, RegistryPath);

    (VOID)g_UhContext.RegisterLength;
    (VOID)UH_FRNUM;
    return status;
}
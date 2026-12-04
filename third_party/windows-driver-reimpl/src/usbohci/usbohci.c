/*
 * usbohci.c — Clean-room C reimplementation of Microsoft's usbohci.sys
 *             ("OHCI USB Miniport Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "OHCI USB Miniport Driver".
 * 2. Mechanism, from an unusually clean import table:
 *      USBPORT.SYS!USBPORT_RegisterUSBPortDriver
 *          - exactly one function is imported from the port class driver. That
 *            single import is the whole relationship: enumeration, URBs, power
 *            and queueing belong to USBPORT; this image only supplies hardware
 *            abstraction.
 *      HAL!KeStallExecutionProcessor
 *          - microsecond busy-waits between OHCI register accesses, i.e. the
 *            controller needs settling time after a write.
 *      ExAllocatePool2 / ExFreePoolWithTag - miniport context.
 *      RtlGetVersion                      - version-dependent behaviour.
 *
 * This is a skeleton-level reconstruction: 25 KB of .text is summarised by the
 * registration block plus the hardware callback shape. The local struct below
 * is a RECONSTRUCTION of USBPORT_DRIVER_OBJECT, not its verified layout.
 *
 * Documented gaps (marked inline):
 *  - The exact USBPORT_DRIVER_OBJECT fields and callback set.
 *  - OHCI register offsets (HcControl / HcCommand / HcInterruptStatus ...).
 *  - Port reset timing and SOF scheduling.
 *  - The handshake details with USBPORT.
 *  - The RtlGetVersion thresholds.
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

#define HO_POOL_TAG 0x6362484fu   /* 'OHbc' */

/*
 * USBPORT_DRIVER_OBJECT: RECONSTRUCTION. Only the fields this skeleton needs
 * are present; the real structure is larger and its layout is a GAP.
 */
typedef struct _HO_DRIVER_OBJECT {
    ULONG   Version;                /* structure version, checked by USBPORT */
    ULONG   NumberOfCallbacks;
    PVOID   HcResetPort;            /* reset one port */
    PVOID   HcReadRegisters;        /* register read */
    PVOID   HcWriteRegisters;       /* register write */
    PVOID   HcInterruptService;     /* interrupt handling */
    PVOID   HcStartPort;            /* port start */
    PVOID   HcStopPort;             /* port stop */
    PVOID   VendorIdList;           /* null-terminated ids: HcVendorAndDevice */
    PVOID   DeviceIdList;
    ULONG   Flags;
} HO_DRIVER_OBJECT, *PHO_DRIVER_OBJECT;

/* USBPORT.SYS entry point (declared locally: no usbport.h in the DDK set). */
typedef NTSTATUS (NTAPI *PUSBPORT_REGISTER_USB_PORT_DRIVER)(_In_ PHO_DRIVER_OBJECT DriverObject,
                                                            _In_ PDRIVER_OBJECT WdmDriverObject,
                                                            _In_ PUNICODE_STRING RegistryPath);

/* OHCI register offsets: GAP, named so they can be filled from the disassembly. */
#define HO_HC_CONTROL          0x00
#define HO_HC_COMMAND          0x04
#define HO_HC_INTERRUPT_STATUS 0x08
#define HO_HC_INTERRUPT_ENABLE 0x0C

typedef struct _HO_CONTEXT {
    PVOID   Registers;
    ULONG   RegisterLength;
    ULONG   VersionMajor;
    ULONG   VersionMinor;
} HO_CONTEXT, *PHO_CONTEXT;

static HO_CONTEXT g_HoContext;
static HO_DRIVER_OBJECT g_HoDriverObject;

/* ------------------------------------------------------------------ */
/* Register access with settle delay                                  */
/* ------------------------------------------------------------------ */

/*
 * OHCI needs a short pause after a control write before the next access is
 * valid. That is the single reason HAL!KeStallExecutionProcessor is imported -
 * a busy-wait in microseconds, not a timer.
 */
static VOID
HoRegisterDelay(VOID)
{
    KeStallExecutionProcessor(1);   /* GAP: the real delay in microseconds */
}

static ULONG
HoReadRegister(_In_ ULONG Offset)
{
    if (g_HoContext.Registers == NULL) {
        return 0;
    }
    return *(volatile ULONG *)((PUCHAR)g_HoContext.Registers + Offset);
}

static VOID
HoWriteRegister(_In_ ULONG Offset, _In_ ULONG Value)
{
    if (g_HoContext.Registers == NULL) {
        return;
    }
    *(volatile ULONG *)((PUCHAR)g_HoContext.Registers + Offset) = Value;
    HoRegisterDelay();
}

/* ------------------------------------------------------------------ */
/* Miniport callbacks (shape only)                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS
HoHcResetPort(_In_ PVOID PortContext)
{
    UNREFERENCED_PARAMETER(PortContext);

    /* GAP: the OHCI port reset sequence (set PR bit, wait, clear). */
    HoWriteRegister(HO_HC_COMMAND, HoReadRegister(HO_HC_COMMAND));
    return STATUS_SUCCESS;
}

static NTSTATUS
HoHcStartPort(_In_ PVOID PortContext)
{
    UNREFERENCED_PARAMETER(PortContext);

    /* GAP: enable the port and program the interrupt mask. */
    HoWriteRegister(HO_HC_INTERRUPT_ENABLE, HoReadRegister(HO_HC_INTERRUPT_ENABLE));
    return STATUS_SUCCESS;
}

static NTSTATUS
HoHcInterruptService(_In_ PVOID Context)
{
    ULONG statusBits;

    UNREFERENCED_PARAMETER(Context);

    statusBits = HoReadRegister(HO_HC_INTERRUPT_STATUS);
    if (statusBits == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    HoWriteRegister(HO_HC_INTERRUPT_STATUS, statusBits);   /* acknowledge */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                        */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING routine;
    PUSBPORT_REGISTER_USB_PORT_DRIVER registerPortDriver;
    RTL_OSVERSIONINFOW version;
    NTSTATUS status;

    RtlZeroMemory(&g_HoContext, sizeof(g_HoContext));
    RtlZeroMemory(&g_HoDriverObject, sizeof(g_HoDriverObject));

    /* RtlGetVersion gates version-specific behaviour. */
    RtlZeroMemory(&version, sizeof(version));
    version.dwOSVersionInfoSize = sizeof(version);
    if (NT_SUCCESS(RtlGetVersion(&version))) {
        g_HoContext.VersionMajor = version.dwMajorVersion;
        g_HoContext.VersionMinor = version.dwMinorVersion;
    }

    /* Build the registration block. Every field is a reconstruction (GAP). */
    g_HoDriverObject.Version = 1;
    g_HoDriverObject.NumberOfCallbacks = 5;
    g_HoDriverObject.HcResetPort = (PVOID)&HoHcResetPort;
    g_HoDriverObject.HcStartPort = (PVOID)&HoHcStartPort;
    g_HoDriverObject.HcInterruptService = (PVOID)&HoHcInterruptService;
    g_HoDriverObject.HcReadRegisters = (PVOID)&HoReadRegister;
    g_HoDriverObject.HcWriteRegisters = (PVOID)&HoWriteRegister;

    RtlInitUnicodeString(&routine, L"USBPORT_RegisterUSBPortDriver");
    registerPortDriver = (PUSBPORT_REGISTER_USB_PORT_DRIVER)MmGetSystemRoutineAddress(&routine);
    if (registerPortDriver == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    status = registerPortDriver(&g_HoDriverObject, DriverObject, RegistryPath);
    (VOID)g_HoContext.RegisterLength;
    return status;
}
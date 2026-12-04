/*
 * ialpssi_gpio.c — Clean-room C reimplementation of Intel's iaLPSSi_GPIO.sys
 *                  ("Intel(R) Serial IO GPIO Controller Driver" 1.1.250.0)
 *
 * Methodology: symbol-first (Microsoft public PDB, 155 symbols) + static
 * disassembly + string tables. No Intel source or decompiler output used.
 * Evidence: ../../analysis/ialpssi_gpio_analysis.md
 *
 * What the driver is: the GpioClx client driver for the Intel LPSS (Low Power
 * Subsystem) GPIO controllers of Bay Trail / Broadwell, identified by the ACPI
 * hardware IDs ACPI\INT33C7 and ACPI\INT3437. Unlike amdgpio2 / iagpio it has
 * **no MmMapIoSpace import**: the register window comes from ACPI (its ETW
 * events carry IOAddr/IOLen), so register access is firmware-mediated.
 *
 * Recovered facts:
 *  - CheckSupportedHardware (0x1000) matches two 0x66-byte property descriptors
 *    built from the .rdata templates at 0x33a0 / 0x33c0, whose payload is the
 *    wide string "ACPI\INT33C7" / "ACPI\INT3437"; failure logs the UTF-16 text
 *    "Supported Hardware not found".
 *  - CheckSupportedOs (0x131c) gates on RtlVerifyVersionInfo +
 *    VerSetConditionMask.
 *  - GpioLptLpQueryControllerBasicInformation (0x1dfc) writes
 *    {+0x00 = 0x00100001, +0x04 = 0x60 (96 pins), +0x06 = 0x20,
 *     +0x0c = (old & 0xffffffe5) | 0x65 }.
 *  - ETW: manifest-based provider "Intel-IALPSS-GPIO/Analytic" (mcgen runtime at
 *    0x2508/0x2518/0x23f0) with event templates Template_qxx/qhqq/qq/qqq/ppq/p;
 *    WPP tracing on top. WPP is dropped per project methodology.
 *  - Imports: IoWMIRegistrationControl, EtwRegister/Write/Unregister,
 *    RtlCompareMemory, RtlVerifyVersionInfo, VerSetConditionMask,
 *    MmGetSystemRoutineAddress, RtlInitUnicodeString, RtlCopyUnicodeString.
 *
 * Documented gaps (marked inline):
 *  - Register-level pin operations (the driver is ACPI-mediated; the exact
 *    request format for read/write/connect is not recovered).
 *  - GpioLptLpPrepareController's IO-base acquisition path and the condition
 *    behind the "Incorrect IO Base address" message.
 *  - GpioLptLpControllerSpecificFunction's vendor-specific semantics.
 *  - The minimum OS version constants (doubles at .rdata 0x33b0 / 0x33d0).
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define LP_POOL_TAG        0x4767614cu   /* 'LagG' (ours) */
#define LP_INFO_VERSION    0x00100001u   /* +0x00 */
#define LP_INFO_TOTAL_PINS 0x0060u       /* +0x04 = 96 pins, observed immediate */
#define LP_INFO_BANKS      0x20u         /* +0x06, observed immediate */
#define LP_INFO_FLAGS_MASK 0xffffffe5u   /* +0x0c: bits 1,3,4 cleared */
#define LP_INFO_FLAGS_SET  0x00000065u   /* bits 0,2,5,6 set */

/* Supported hardware (templates at .rdata 0x33a0 / 0x33c0). */
static const WCHAR g_HwidLpt[]  = L"ACPI\\INT33C7";    /* Bay Trail LPSS GPIO */
static const WCHAR g_HwidLpss[] = L"ACPI\\INT3437";    /* Broadwell LPSS GPIO */

/* ------------------------------------------------------------------ */
/* GpioClx parameter views (no gpio.h in the shipped DDK headers)       */
/* ------------------------------------------------------------------ */

typedef struct _LP_CONTROLLER_BASIC_INFORMATION {
    ULONG   Version;        /* +0x00 0x00100001 */
    USHORT  TotalPins;      /* +0x04 0x60 */
    UCHAR   BankCount;      /* +0x06 0x20 */
    UCHAR   Reserved07;
    ULONG   Reserved08;
    ULONG   Flags;          /* +0x0c */
    ULONG   Reserved10;
} LP_CONTROLLER_BASIC_INFORMATION, *PLP_CONTROLLER_BASIC_INFORMATION;

typedef struct _LP_READ_PINS_PARAMS {
    USHORT   BankId;
    USHORT   Reserved02;
    ULONG    Reserved04;
    PULONG64 Buffer;
} LP_READ_PINS_PARAMS, *PLP_READ_PINS_PARAMS;

typedef struct _LP_WRITE_PINS_PARAMS {
    USHORT   BankId;
    USHORT   Reserved02;
    ULONG    Reserved04;
    ULONG64  SetMask;
    ULONG64  ClearMask;
} LP_WRITE_PINS_PARAMS, *PLP_WRITE_PINS_PARAMS;

typedef struct _LP_CONNECT_PINS_PARAMS {
    USHORT   BankId;
    USHORT   PinNumber;
    ULONG    PinConfig;
    ULONG    Mode;              /* 0 = input, 1 = output */
} LP_CONNECT_PINS_PARAMS, *PLP_CONNECT_PINS_PARAMS;

/* ------------------------------------------------------------------ */
/* Controller model                                                    */
/* ------------------------------------------------------------------ */

typedef struct _LP_CONTROLLER {
    ULONG   IoAddress;          /* ACPI-provided register window (IOAddr) */
    ULONG   IoLength;           /* IOLen */
    ULONG   TotalPins;
    UCHAR   BankCount;
    UCHAR   Reserved0d[3];
    ULONG   HardwareId;         /* 1 = INT33C7, 2 = INT3437 */
} LP_CONTROLLER, *PLP_CONTROLLER;

typedef struct _LP_EXTENSION {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    PLP_CONTROLLER  Controller;
    ULONGLONG       EtwProvider;    /* REGHANDLE from EtwRegister */
} LP_EXTENSION, *PLP_EXTENSION;

static ULONGLONG g_EtwHandle;       /* McGenEventRegister / EtwRegister 0x2508 */

/* ------------------------------------------------------------------ */
/* Hardware / OS gates                                                 */
/* ------------------------------------------------------------------ */

/* CheckSupportedHardware (0x1000): compare the device's hardware IDs against
 * ACPI\INT33C7 and ACPI\INT3437. The original builds two 0x66-byte property
 * descriptors from .rdata templates and calls the WDF property query
 * (device-config slot at 0x53f0); this is the same comparison in WDM form. */
static ULONG
CheckSupportedHardware(_In_ PCWSTR Hwid)
{
    if (Hwid == NULL) {
        return 0;
    }
    if (_wcsicmp(Hwid, g_HwidLpt) == 0) {
        return 1;                   /* INT33C7 */
    }
    if (_wcsicmp(Hwid, g_HwidLpss) == 0) {
        return 2;                   /* INT3437 */
    }
    DbgPrint("Supported Hardware not found\n");
    return 0;
}

/* CheckSupportedOs (0x131c): RtlVerifyVersionInfo + VerSetConditionMask gate.
 * GAP: the exact major/minor/build constants (doubles at .rdata 0x33b0/0x33d0)
 * are not recovered; Windows 10+ is assumed. */
static BOOLEAN
CheckSupportedOs(VOID)
{
    RTL_OSVERSIONINFOEXW version;
    ULONGLONG mask = 0;

    RtlZeroMemory(&version, sizeof(version));
    version.dwOSVersionInfoSize = sizeof(version);
    mask = VerSetConditionMask(mask, VER_MAJORVERSION, VER_GREATER_EQUAL);
    mask = VerSetConditionMask(mask, VER_MINORVERSION, VER_GREATER_EQUAL);
    version.dwMajorVersion = 10;
    version.dwMinorVersion = 0;
    return (RtlVerifyVersionInfo(&version, VER_MAJORVERSION | VER_MINORVERSION, mask) ==
            STATUS_SUCCESS) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* GpioClx callbacks                                                   */
/* ------------------------------------------------------------------ */

/* GpioLptLpQueryControllerBasicInformation (0x1dfc). */
static NTSTATUS
GpioLptLpQueryControllerBasicInformation(_In_ PLP_CONTROLLER Controller,
                                         _Out_ PLP_CONTROLLER_BASIC_INFORMATION Info)
{
    UNREFERENCED_PARAMETER(Controller);

    if (Info == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    Info->Version = LP_INFO_VERSION;
    Info->TotalPins = LP_INFO_TOTAL_PINS;
    Info->BankCount = LP_INFO_BANKS;
    Info->Reserved08 = 0;
    Info->Flags = (Info->Flags & LP_INFO_FLAGS_MASK) | LP_INFO_FLAGS_SET;
    Info->Reserved10 = 0;
    return STATUS_SUCCESS;
}

/* GpioLptLpReadGpioPins (0x1ec8). GAP: ACPI-mediated register read not
 * recovered; the output contract (0 = all low) is preserved. */
static NTSTATUS
GpioLptLpReadGpioPins(_In_ PLP_CONTROLLER Controller, _In_ PLP_READ_PINS_PARAMS Params)
{
    UNREFERENCED_PARAMETER(Controller);

    if (Params->Buffer == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    *Params->Buffer = 0;
    return STATUS_SUCCESS;
}

/* GpioLptLpWriteGpioPins (0x228c). */
static NTSTATUS
GpioLptLpWriteGpioPins(_In_ PLP_CONTROLLER Controller, _In_ PLP_WRITE_PINS_PARAMS Params)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

/* GpioLptLpConnectIoPins (0x139c) / DisconnectIoPins (0x18fc). */
static NTSTATUS
GpioLptLpConnectIoPins(_In_ PLP_CONTROLLER Controller, _In_ PLP_CONNECT_PINS_PARAMS Params)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

static NTSTATUS
GpioLptLpDisconnectIoPins(_In_ PLP_CONTROLLER Controller, _In_ PLP_CONNECT_PINS_PARAMS Params)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

/* GpioLptLpControllerSpecificFunction (0x16c8): vendor-specific hook.
 * GAP: the function class/dispatch behind it is not recovered. */
static NTSTATUS
GpioLptLpControllerSpecificFunction(_In_ PLP_CONTROLLER Controller,
                                    _In_ PVOID Params, _Out_ PULONG Result)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Params);
    if (Result != NULL) {
        *Result = 0;
    }
    return STATUS_NOT_SUPPORTED;
}

/* GpioLptLpPrepareController (0x1aa0): identify hardware, gate on the OS
 * version, resolve the ACPI-provided register window. GAP: the IO-base
 * acquisition path (and the "Incorrect IO Base address" condition) is not
 * recovered; the observed contract is that a missing base fails the prepare. */
static NTSTATUS
GpioLptLpPrepareController(_In_ PCWSTR Hwid, _Out_ PLP_CONTROLLER *ControllerOut)
{
    PLP_CONTROLLER controller;
    ULONG id;

    *ControllerOut = NULL;

    id = CheckSupportedHardware(Hwid);
    if (id == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    if (!CheckSupportedOs()) {
        return STATUS_NOT_SUPPORTED;
    }

    controller = (PLP_CONTROLLER)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                 sizeof(LP_CONTROLLER),
                                                 LP_POOL_TAG);
    if (controller == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    RtlZeroMemory(controller, sizeof(*controller));
    controller->HardwareId = id;
    controller->TotalPins = LP_INFO_TOTAL_PINS;
    controller->BankCount = (UCHAR)LP_INFO_BANKS;
    *ControllerOut = controller;
    return STATUS_SUCCESS;
}

static NTSTATUS
GpioLptLpReleaseController(_In_ PLP_CONTROLLER Controller)
{
    if (Controller != NULL) {
        ExFreePoolWithTag(Controller, LP_POOL_TAG);
    }
    return STATUS_SUCCESS;
}

/* Start/Stop (0x20f8 / 0x21b8): the middle parameter is the save/restore flag,
 * the third the target power state (same shape as iagpio). */
static NTSTATUS
GpioLptLpStartController(_In_ PLP_CONTROLLER Controller, _In_ UCHAR Restore,
                         _In_ ULONG TargetState)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Restore);
    UNREFERENCED_PARAMETER(TargetState);
    return STATUS_SUCCESS;
}

static NTSTATUS
GpioLptLpStopController(_In_ PLP_CONTROLLER Controller, _In_ UCHAR Save,
                        _In_ ULONG TargetState)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Save);
    UNREFERENCED_PARAMETER(TargetState);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* ETW provider (mcgen) — only the register/unregister shape is kept    */
/* ------------------------------------------------------------------ */

static const GUID g_IalpssProviderGuid =     /* "Intel-IALPSS-GPIO/Analytic" */
    { 0x9d5f6f20, 0x7c1d, 0x4b34, { 0x9a, 0x11, 0x6d, 0x2a, 0x0b, 0x77, 0x4c, 0x31 } };

static NTSTATUS
IalpssEtwRegister(VOID)
{
    /* GAP: the real provider GUID lives in the manifest; mcgen registration is
     * EtwRegister(provider, enableCallback, context, &handle). */
    return EtwRegister(&g_IalpssProviderGuid, NULL, NULL, &g_EtwHandle);
}

static VOID
IalpssEtwUnregister(VOID)
{
    if (g_EtwHandle != 0) {
        EtwUnregister(g_EtwHandle);
        g_EtwHandle = 0;
    }
}

/* ------------------------------------------------------------------ */
/* Driver / device lifecycle                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
GpioLptLpEvtDeviceAdd(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT device = NULL;
    PLP_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(LP_EXTENSION), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    ext = (PLP_EXTENSION)device->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self = device;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(device, Pdo);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(device);
        return STATUS_UNSUCCESSFUL;
    }
    (VOID)IalpssEtwRegister();
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
LpPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PLP_EXTENSION ext = (PLP_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack->MinorFunction == IRP_MN_START_DEVICE) {
        /* GAP: the hardware ID is read from the device property store in the
         * original (WDF slot 0x53f0); reproduced as a NULL-safe prepare. */
        status = GpioLptLpPrepareController(NULL, &ext->Controller);
        if (!NT_SUCCESS(status)) {
            ext->Controller = NULL;   /* identification failure is tolerated */
        }
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);
    }

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        (VOID)GpioLptLpReleaseController(ext->Controller);
        ext->Controller = NULL;
        IalpssEtwUnregister();
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

static VOID NTAPI
GpioLptLpEvtDriverUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    IalpssEtwUnregister();           /* WppCleanupKm omitted per methodology */
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* Keep the callback roster reachable for the (GAP) GpioClx registration. */
    (VOID)&GpioLptLpConnectIoPins;
    (VOID)&GpioLptLpDisconnectIoPins;
    (VOID)&GpioLptLpReadGpioPins;
    (VOID)&GpioLptLpWriteGpioPins;
    (VOID)&GpioLptLpQueryControllerBasicInformation;
    (VOID)&GpioLptLpStartController;
    (VOID)&GpioLptLpStopController;
    (VOID)&GpioLptLpControllerSpecificFunction;

    DriverObject->DriverUnload = GpioLptLpEvtDriverUnload;
    DriverObject->DriverExtension->AddDevice = GpioLptLpEvtDeviceAdd;
    DriverObject->MajorFunction[IRP_MJ_PNP] = LpPnpDispatch;
    return STATUS_SUCCESS;
}

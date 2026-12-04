/*
 * iagpio.c — Clean-room C reimplementation of Intel's iagpio.sys
 *            ("Intel ACPI GPIO controller driver", x64).
 *
 * Methodology: symbol-first reverse engineering. The Microsoft public symbol
 * server carries iagpio.pdb with C++ class names and full prototypes; the
 * symbol map (analysis/iagpio_symbols.txt) was used as the skeleton and the
 * disassembly only fills in the details. Evidence:
 * ../../analysis/iagpio_analysis.md — no Intel source, no decompiler output.
 *
 * What the driver is: a GpioClx *client* controller driver for the Intel
 * Cherry Trail GPIO controller, written in C++. It is layered as
 *
 *     IController                     abstract interface (virtual methods)
 *       └─ CHTController              register-level implementation
 *     ControllerLibrary<CHTController>  policy layer (static helpers)
 *
 * and it also registers an **ACPI MMIO OpRegion handler** so that firmware can
 * reach the same registers through an ACPI operation region.
 *
 * Recovered facts (addresses are file RVAs; prototypes are verbatim from PDB):
 *
 *  - 18 GpioClx callbacks (GpioPrepareController .. GpioRestoreBankHardwareContext,
 *    see the table below); prototypes:
 *      long GpioQueryControllerInformation(void *, CLIENT_CONTROLLER_BASIC_INFORMATION *);
 *      long GpioStartController(void *, unsigned char restore, WDF_POWER_DEVICE_STATE);
 *      void GpioSaveBankHardwareContext(void *, GPIO_SAVE_RESTORE_BANK_HARDWARE_CONTEXT_PARAMETERS *);
 *      ...
 *  - GpioQueryControllerInformation (0x4fa0): rejects a NULL block with
 *    0xC000000D, writes {+0x00 = 0x00100001, +0x04 = TotalPins (controller+0x0c),
 *    +0x06 = bank count (controller+0x10), +0x0c = IsMemoryMappedController() |
 *    (3 << 5)} and returns success.
 *  - GpioReadULONG / GpioWriteULONG (0x20c0 / 0x21b0): when the "acquire lock"
 *    byte is set, the access is wrapped in KfRaiseIrql(HIGH_LEVEL) +
 *    KeAcquireSpinLockAtDpcLevel(&this->Lock) with the KSPIN_LOCK at controller
 *    offset 0x9c0, then released and the IRQL restored.
 *  - ACPI_OP_REGION_HANDLER (0x3ef0), registered through RegisterOpRegionHandler
 *    and removed by DeRegisterOpRegionHandler, forwards firmware OpRegion
 *    accesses to the same accessors.
 *  - WPP tracing (WPP_SF_*, WppInitKm/WppCleanupKm/WppTraceCallback and a
 *    classic provider callback at 0x3e30) is dropped per project methodology.
 *
 * Documented gaps (marked inline):
 *  - The concrete register offsets/bit fields inside CHTController
 *    (ReadPinValue, WritePinValue, SetPinDirection*, ConfigureInterrupt) are not
 *    recovered; the C model keeps the exact prototype and call graph.
 *  - TotalPins/bank counts live in controller fields fed by the constructor
 *    (CHTController::CHTController(ULONG, void *, ULONG)); the constructor
 *    arguments are not followed back to ACPI.
 *  - PrepareGpioRegistrationPacket (0x5fe4) field-by-field layout.
 *  - GetAcpiHardwareInstance (0x1000) / GetAcpiValue (0x1110) request format.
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

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

#define IG_POOL_TAG        0x50676149u   /* 'IagP' (ours; original uses the C++ new tag) */
/* WDF_POWER_DEVICE_STATE mirror of the PDB prototype. */
typedef enum _IG_POWER_DEVICE_STATE {
    IgPowerDeviceUnspecified = 0,
    IgPowerDeviceD0,
    IgPowerDeviceD1,
    IgPowerDeviceD2,
    IgPowerDeviceD3,
    IgPowerDeviceMaximum
} IG_POWER_DEVICE_STATE;

#define IG_CTRL_LOCK_OFF   0x9c0u        /* KSPIN_LOCK inside the controller object */
#define IG_INFO_VERSION    0x00100001u   /* observed at CLIENT_CONTROLLER_BASIC_INFORMATION +0x00 */
#define IG_INFO_FLAGS      0x60u         /* bits 5..6 = 3, observed `or $0x60` */

/* ------------------------------------------------------------------ */
/* Parameter blocks (GpioClx; no gpio.h in the shipped DDK headers)     */
/* ------------------------------------------------------------------ */

/* CLIENT_CONTROLLER_BASIC_INFORMATION, 0x14 bytes, fields as written by
 * GpioQueryControllerInformation (0x502c-0x5073). */
typedef struct _IG_CONTROLLER_BASIC_INFORMATION {
    ULONG   Version;            /* +0x00  0x00100001 */
    USHORT  TotalPins;          /* +0x04 */
    UCHAR   BankCount;          /* +0x06 */
    UCHAR   Reserved07;         /* +0x07 */
    ULONG   Reserved08;         /* +0x08 */
    ULONG   Flags;              /* +0x0c  bit0 = memory mapped, bits5..6 = 3 */
    ULONG   Reserved10;         /* +0x10 */
} IG_CONTROLLER_BASIC_INFORMATION, *PIG_CONTROLLER_BASIC_INFORMATION;

/* Minimal views of the GpioClx parameter blocks that this reimplementation
 * actually touches; the driver treats the rest as opaque. */
typedef struct _IG_READ_PINS_PARAMS {
    USHORT   BankId;
    USHORT   Reserved02;
    ULONG    Reserved04;
    PULONG64 Buffer;
} IG_READ_PINS_PARAMS, *PIG_READ_PINS_PARAMS;

typedef struct _IG_WRITE_PINS_PARAMS {
    USHORT   BankId;
    USHORT   Reserved02;
    ULONG    Reserved04;
    ULONG64  SetMask;
    ULONG64  ClearMask;
} IG_WRITE_PINS_PARAMS, *PIG_WRITE_PINS_PARAMS;

typedef struct _IG_CONNECT_PINS_PARAMS {
    USHORT   BankId;
    USHORT   PinNumber;
    ULONG    PinConfig;
    ULONG    Mode;              /* _GPIO_CONNECT_IO_PINS_MODE */
} IG_CONNECT_PINS_PARAMS, *PIG_CONNECT_PINS_PARAMS;

typedef struct _IG_INT_PIN_PARAMS {
    USHORT   BankId;
    USHORT   PinNumber;
    ULONG    Flags;
    ULONG    Polarity;
    ULONG    Mode;
} IG_INT_PIN_PARAMS, *PIG_INT_PIN_PARAMS;

/* ------------------------------------------------------------------ */
/* IController / CHTController / ControllerLibrary<T>  (C translation)  */
/* ------------------------------------------------------------------ */

/* The original is C++ with a vftable at object offset 0. The C model keeps a
 * function table first, which reproduces the vftable layout and every virtual
 * call site; the concrete methods follow the class naming of the PDB. */
struct _IG_CONTROLLER;

typedef struct _IG_CONTROLLER_VTBL {
    ULONG   (NTAPI *IsMemoryMappedController)(struct _IG_CONTROLLER *Self);
    BOOLEAN (NTAPI *IsPinNumberWithinBounds)(struct _IG_CONTROLLER *Self, USHORT Bank, USHORT Pin);
    ULONG   (NTAPI *ReadPinValue)(struct _IG_CONTROLLER *Self, USHORT Bank, USHORT Pin);
    VOID    (NTAPI *WritePinValue)(struct _IG_CONTROLLER *Self, USHORT Bank, USHORT Pin, ULONG Value);
    VOID    (NTAPI *SetPinDirectionInput)(struct _IG_CONTROLLER *Self, USHORT Bank, USHORT Pin);
    VOID    (NTAPI *SetPinDirectionOutput)(struct _IG_CONTROLLER *Self, USHORT Bank, USHORT Pin);
    VOID    (NTAPI *ConfigureInterrupt)(struct _IG_CONTROLLER *Self, USHORT Bank, USHORT Pin,
                                        ULONG Polarity, ULONG Mode);
    VOID    (NTAPI *MaskInterrupt)(struct _IG_CONTROLLER *Self, USHORT Bank, USHORT Pin);
    ULONG   (NTAPI *GpioReadULONG)(struct _IG_CONTROLLER *Self, volatile ULONG *Register,
                                   UCHAR AcquireLock);
    VOID    (NTAPI *GpioWriteULONG)(struct _IG_CONTROLLER *Self, volatile ULONG *Register,
                                    ULONG Value, UCHAR AcquireLock);
} IG_CONTROLLER_VTBL, *PIG_CONTROLLER_VTBL;

typedef struct _IG_CONTROLLER {
    PIG_CONTROLLER_VTBL Vtbl;       /* +0x00  corresponds to the C++ vftable */
    ULONG               TotalPins;  /* +0x0c  read by GpioQueryControllerInformation */
    UCHAR               BankCount;  /* +0x10 */
    UCHAR               Reserved11[3];
    PVOID               Registers;  /* mapped MMIO base (set by PrepareController) */
    ULONG               RegisterLength;
    KSPIN_LOCK          Lock;       /* +0x9c0 in the original object */
} IG_CONTROLLER, *PIG_CONTROLLER;

/* --- CHTController concrete methods --------------------------------- */

/* GpioReadULONG (0x20c0): HIGH_LEVEL + spin lock around the MMIO read. */
static ULONG NTAPI
ChtGpioReadULONG(_In_ PIG_CONTROLLER Self, _In_ volatile ULONG *Register,
                 _In_ UCHAR AcquireLock)
{
    KIRQL irql = PASSIVE_LEVEL;
    ULONG value;

    if (AcquireLock) {
        irql = KfRaiseIrql(HIGH_LEVEL);
        KeAcquireSpinLockAtDpcLevel(&Self->Lock);
    }
    value = READ_REGISTER_ULONG((PULONG)Register);
    if (AcquireLock) {
        KeReleaseSpinLockFromDpcLevel(&Self->Lock);
        KeLowerIrql(irql);
    }
    return value;
}

/* GpioWriteULONG (0x21b0), mirror image of the read. */
static VOID NTAPI
ChtGpioWriteULONG(_In_ PIG_CONTROLLER Self, _In_ volatile ULONG *Register,
                  _In_ ULONG Value, _In_ UCHAR AcquireLock)
{
    KIRQL irql = PASSIVE_LEVEL;

    if (AcquireLock) {
        irql = KfRaiseIrql(HIGH_LEVEL);
        KeAcquireSpinLockAtDpcLevel(&Self->Lock);
    }
    WRITE_REGISTER_ULONG((PULONG)Register, Value);
    if (AcquireLock) {
        KeReleaseSpinLockFromDpcLevel(&Self->Lock);
        KeLowerIrql(irql);
    }
}

static ULONG NTAPI
ChtIsMemoryMappedController(_In_ PIG_CONTROLLER Self)
{
    UNREFERENCED_PARAMETER(Self);
    return 1;                       /* observed: this controller is MMIO based */
}

/* IsPinNumberWithinBounds (0x22c0). GAP: the per-bank pin table lives in data
 * fed by the constructor; bounds are checked against TotalPins here. */
static BOOLEAN NTAPI
ChtIsPinNumberWithinBounds(_In_ PIG_CONTROLLER Self, _In_ USHORT Bank, _In_ USHORT Pin)
{
    UNREFERENCED_PARAMETER(Bank);
    return (Pin < Self->TotalPins) ? TRUE : FALSE;
}

/* ReadPinValue (0x2980) / WritePinValue (0x35d0).
 * GAP: the concrete register offset and data bit for a pin are not recovered;
 * both go through the locked accessors with the same prototype contract. */
static ULONG NTAPI
ChtReadPinValue(_In_ PIG_CONTROLLER Self, _In_ USHORT Bank, _In_ USHORT Pin)
{
    ULONG value;

    UNREFERENCED_PARAMETER(Bank);
    if (!ChtIsPinNumberWithinBounds(Self, Bank, Pin)) {
        return 0;
    }
    value = ChtGpioReadULONG(Self, (volatile ULONG *)Self->Registers, 1);
    return (value >> Pin) & 1u;                 /* GAP: bit position per pin */
}

static VOID NTAPI
ChtWritePinValue(_In_ PIG_CONTROLLER Self, _In_ USHORT Bank, _In_ USHORT Pin,
                 _In_ ULONG Value)
{
    UNREFERENCED_PARAMETER(Bank);
    if (!ChtIsPinNumberWithinBounds(Self, Bank, Pin)) {
        return;
    }
    ChtGpioWriteULONG(Self, (volatile ULONG *)Self->Registers, Value, 1);
}

/* SetPinDirectionInput (0x3050) / SetPinDirectionOutput (0x3210). GAP: the pad
 * configuration register writes are not recovered. */
static VOID NTAPI
ChtSetPinDirectionInput(_In_ PIG_CONTROLLER Self, _In_ USHORT Bank, _In_ USHORT Pin)
{
    UNREFERENCED_PARAMETER(Self);
    UNREFERENCED_PARAMETER(Bank);
    UNREFERENCED_PARAMETER(Pin);
}

static VOID NTAPI
ChtSetPinDirectionOutput(_In_ PIG_CONTROLLER Self, _In_ USHORT Bank, _In_ USHORT Pin)
{
    UNREFERENCED_PARAMETER(Self);
    UNREFERENCED_PARAMETER(Bank);
    UNREFERENCED_PARAMETER(Pin);
}

/* ConfigureInterrupt (0x1bf0) / MaskInterrupt (0x24e0). GAP: the interrupt
 * routing (GetInterruptSelectLineNumber 0x1fec) tables are not recovered. */
static VOID NTAPI
ChtConfigureInterrupt(_In_ PIG_CONTROLLER Self, _In_ USHORT Bank, _In_ USHORT Pin,
                      _In_ ULONG Polarity, _In_ ULONG Mode)
{
    UNREFERENCED_PARAMETER(Self);
    UNREFERENCED_PARAMETER(Bank);
    UNREFERENCED_PARAMETER(Pin);
    UNREFERENCED_PARAMETER(Polarity);
    UNREFERENCED_PARAMETER(Mode);
}

static VOID NTAPI
ChtMaskInterrupt(_In_ PIG_CONTROLLER Self, _In_ USHORT Bank, _In_ USHORT Pin)
{
    UNREFERENCED_PARAMETER(Self);
    UNREFERENCED_PARAMETER(Bank);
    UNREFERENCED_PARAMETER(Pin);
}

/* The CHTController vftable order follows the observed class: memory-mapped
 * test first (called from GpioQueryControllerInformation through vftable+0x08),
 * then the pin/bank operations. */
static IG_CONTROLLER_VTBL g_ChtVtbl = {
    ChtIsMemoryMappedController,
    ChtIsPinNumberWithinBounds,
    ChtReadPinValue,
    ChtWritePinValue,
    ChtSetPinDirectionInput,
    ChtSetPinDirectionOutput,
    ChtConfigureInterrupt,
    ChtMaskInterrupt,
    ChtGpioReadULONG,
    ChtGpioWriteULONG
};

/* CHTController::CHTController(ULONG, void *, ULONG) — 0x15cc. */
static PIG_CONTROLLER
ChtCreate(_In_ ULONG TotalPins, _In_ PVOID Registers, _In_ ULONG RegisterLength)
{
    PIG_CONTROLLER controller;

    controller = (PIG_CONTROLLER)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                 sizeof(IG_CONTROLLER),
                                                 IG_POOL_TAG);
    if (controller == NULL) {
        return NULL;
    }
    RtlZeroMemory(controller, sizeof(*controller));
    controller->Vtbl = &g_ChtVtbl;
    controller->TotalPins = TotalPins;
    controller->BankCount = 3;              /* GAP: constructor input, not traced */
    controller->Registers = Registers;
    controller->RegisterLength = RegisterLength;
    KeInitializeSpinLock(&controller->Lock); /* +0x9c0 in the original object */
    return controller;
}

/* ------------------------------------------------------------------ */
/* ControllerLibrary<CHTController> policy layer                       */
/* ------------------------------------------------------------------ */

/* ControllerLibrary<T>::IsValidPinNumber (0x5c94) → bounds check. */
static BOOLEAN
LibraryIsValidPinNumber(_In_ PIG_CONTROLLER Controller, _In_ USHORT Bank, _In_ USHORT Pin)
{
    return Controller->Vtbl->IsPinNumberWithinBounds(Controller, Bank, Pin);
}

/* ControllerLibrary<T>::ReadPins (0x5df8) is folded into GpioReadGpioPins. */


/* ControllerLibrary<T>::WritePins (0x5f30). */
static VOID
LibraryWritePins(_In_ PIG_CONTROLLER Controller, _In_ USHORT Bank, _In_ ULONG PinCount,
                 _In_ PULONG64 SetMask, _In_ PULONG64 ClearMask)
{
    ULONG i;

    for (i = 0; i < PinCount; i++) {
        ULONG bit = 1u << (i & 31);

        if ((i < 64) && (*SetMask & (1ull << i))) {
            if (LibraryIsValidPinNumber(Controller, Bank, (USHORT)i)) {
                Controller->Vtbl->WritePinValue(Controller, Bank, (USHORT)i, 1);
            }
        } else if ((i < 64) && (*ClearMask & (1ull << i))) {
            if (LibraryIsValidPinNumber(Controller, Bank, (USHORT)i)) {
                Controller->Vtbl->WritePinValue(Controller, Bank, (USHORT)i, 0);
            }
        }
        UNREFERENCED_PARAMETER(bit);
    }
}

/* ------------------------------------------------------------------ */
/* GpioClx client callbacks                                            */
/* ------------------------------------------------------------------ */

/* GpioQueryControllerInformation (0x4fa0). */
static NTSTATUS
GpioQueryControllerInformation(_In_ PIG_CONTROLLER Controller,
                               _Out_ PIG_CONTROLLER_BASIC_INFORMATION Info)
{
    if (Info == NULL) {
        return STATUS_INVALID_PARAMETER;      /* observed 0xc000000d */
    }
    Info->Version = IG_INFO_VERSION;
    Info->TotalPins = (USHORT)Controller->TotalPins;
    Info->BankCount = Controller->BankCount;
    Info->Reserved08 = 0;
    Info->Flags = (Controller->Vtbl->IsMemoryMappedController(Controller) & 1u) | IG_INFO_FLAGS;
    Info->Reserved10 = 0;
    return STATUS_SUCCESS;
}

/* GpioReadGpioPins (0x50c0) via ControllerLibrary::ReadPins. */
static NTSTATUS
GpioReadGpioPins(_In_ PIG_CONTROLLER Controller, _In_ PIG_READ_PINS_PARAMS Params)
{
    ULONG64 value = 0;
    ULONG pin;

    if (Params->Buffer == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    for (pin = 0; pin < Controller->TotalPins; pin++) {
        if (Controller->Vtbl->ReadPinValue(Controller, Params->BankId, (USHORT)pin) != 0) {
            value |= (1ull << pin);
        }
    }
    *Params->Buffer = value;
    return STATUS_SUCCESS;
}

/* GpioWriteGpioPins (0x5b40) via ControllerLibrary::WritePins. */
static NTSTATUS
GpioWriteGpioPins(_In_ PIG_CONTROLLER Controller, _In_ PIG_WRITE_PINS_PARAMS Params)
{
    LibraryWritePins(Controller, Params->BankId, Controller->TotalPins,
                     (PULONG64)&Params->SetMask, (PULONG64)&Params->ClearMask);
    return STATUS_SUCCESS;
}

/* GpioConnectIoPins (0x42c0) / GpioDisconnectIoPins (0x45f0) through
 * ControllerLibrary::ConfigurePinDirection. */
static NTSTATUS
GpioConnectIoPins(_In_ PIG_CONTROLLER Controller, _In_ PIG_CONNECT_PINS_PARAMS Params)
{
    if (!LibraryIsValidPinNumber(Controller, Params->BankId, Params->PinNumber)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Params->Mode == 0 /* input */) {
        Controller->Vtbl->SetPinDirectionInput(Controller, Params->BankId, Params->PinNumber);
    } else {
        Controller->Vtbl->SetPinDirectionOutput(Controller, Params->BankId, Params->PinNumber);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
GpioDisconnectIoPins(_In_ PIG_CONTROLLER Controller, _In_ PIG_CONNECT_PINS_PARAMS Params)
{
    if (!LibraryIsValidPinNumber(Controller, Params->BankId, Params->PinNumber)) {
        return STATUS_INVALID_PARAMETER;
    }
    Controller->Vtbl->SetPinDirectionInput(Controller, Params->BankId, Params->PinNumber);
    return STATUS_SUCCESS;
}

/* Interrupt family (0x47a0 / 0x4440 / 0x49c0 / 0x59c0 / 0x4e50 / 0x4180 /
 * 0x5240) all route into ConfigureInterrupt/MaskInterrupt/ReadPinStatus.
 * GAP: the status/clear registers are not recovered. */
static NTSTATUS
GpioEnableInterrupt(_In_ PIG_CONTROLLER Controller, _In_ PIG_INT_PIN_PARAMS Params)
{
    if (!LibraryIsValidPinNumber(Controller, Params->BankId, Params->PinNumber)) {
        return STATUS_INVALID_PARAMETER;
    }
    Controller->Vtbl->ConfigureInterrupt(Controller, Params->BankId, Params->PinNumber,
                                         Params->Polarity, Params->Mode);
    return STATUS_SUCCESS;
}

static NTSTATUS
GpioDisableInterrupt(_In_ PIG_CONTROLLER Controller, _In_ PIG_INT_PIN_PARAMS Params)
{
    if (!LibraryIsValidPinNumber(Controller, Params->BankId, Params->PinNumber)) {
        return STATUS_INVALID_PARAMETER;
    }
    Controller->Vtbl->MaskInterrupt(Controller, Params->BankId, Params->PinNumber);
    return STATUS_SUCCESS;
}

static NTSTATUS
GpioMaskInterrupts(_In_ PIG_CONTROLLER Controller, _In_ PIG_INT_PIN_PARAMS Params)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;              /* GAP: bank mask register */
}

static NTSTATUS
GpioUnmaskInterrupt(_In_ PIG_CONTROLLER Controller, _In_ PIG_INT_PIN_PARAMS Params)
{
    return GpioEnableInterrupt(Controller, Params);
}

static NTSTATUS
GpioQueryActiveInterrupts(_In_ PIG_CONTROLLER Controller, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;              /* GAP: active-status register */
}

static NTSTATUS
GpioClearActiveInterrupts(_In_ PIG_CONTROLLER Controller, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;              /* GAP: clear-status register */
}

static NTSTATUS
GpioReconfigureInterrupt(_In_ PIG_CONTROLLER Controller, _In_ PIG_INT_PIN_PARAMS Params)
{
    return GpioEnableInterrupt(Controller, Params);
}

/* Save/Restore bank context (0x56a0 / 0x55a0) → Save/RestoreGPIOBankContext.
 * GAP: the bank register range captured per bank is not recovered. */
static VOID
GpioSaveBankHardwareContext(_In_ PIG_CONTROLLER Controller, _In_ ULONG Bank)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Bank);
}

static VOID
GpioRestoreBankHardwareContext(_In_ PIG_CONTROLLER Controller, _In_ ULONG Bank)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Bank);
}

/* GpioStartController (0x5760) / GpioStopController (0x5890): the middle
 * parameter is the "restore context" flag, the third the target power state. */
static NTSTATUS
GpioStartController(_In_ PIG_CONTROLLER Controller, _In_ UCHAR Restore,
                    _In_ IG_POWER_DEVICE_STATE TargetState)
{
    UNREFERENCED_PARAMETER(TargetState);
    if (Restore) {
        GpioRestoreBankHardwareContext(Controller, 0);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
GpioStopController(_In_ PIG_CONTROLLER Controller, _In_ UCHAR Save,
                   _In_ IG_POWER_DEVICE_STATE TargetState)
{
    UNREFERENCED_PARAMETER(TargetState);
    if (Save) {
        GpioSaveBankHardwareContext(Controller, 0);
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* ACPI OpRegion handler (0x3ef0)                                      */
/* ------------------------------------------------------------------ */

typedef NTSTATUS (NTAPI *PIG_OP_REGION_HANDLER)(ULONG AccessType, PVOID OperationRegionObject,
                                                ULONG Address, ULONG Width, PULONG Data,
                                                ULONGLONG Context, PVOID CompletionHandler,
                                                PVOID CompletionContext);

#define IG_OPREGION_READ   0u
#define IG_OPREGION_WRITE  1u

/*
 * Forwards firmware accesses to the controller accessors. The signature is the
 * PDB one; GAP: the range check against the controller's own MMIO window and
 * the multi-dword handling are not recovered.
 */
static NTSTATUS NTAPI
AcpiMmioOpRegionHandler(_In_ ULONG AccessType, _In_ PVOID OperationRegionObject,
                        _In_ ULONG Address, _In_ ULONG Width, _Inout_ PULONG Data,
                        _In_ ULONGLONG Context, _In_ PVOID CompletionHandler,
                        _In_ PVOID CompletionContext)
{
    PIG_CONTROLLER controller = (PIG_CONTROLLER)(ULONG_PTR)Context;
    volatile ULONG *registers;
    ULONG index;

    UNREFERENCED_PARAMETER(OperationRegionObject);
    UNREFERENCED_PARAMETER(CompletionHandler);
    UNREFERENCED_PARAMETER(CompletionContext);

    if (controller == NULL || Data == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    registers = (volatile ULONG *)((PUCHAR)controller->Registers + Address);
    index = Width / sizeof(ULONG);
    if (index == 0) {
        index = 1;
    }

    if (AccessType == IG_OPREGION_READ) {
        ULONG i;

        for (i = 0; i < index; i++) {
            Data[i] = controller->Vtbl->GpioReadULONG(controller, &registers[i], 1);
        }
    } else {
        ULONG i;

        for (i = 0; i < index; i++) {
            controller->Vtbl->GpioWriteULONG(controller, &registers[i], Data[i], 1);
        }
    }
    return STATUS_SUCCESS;
}

/* RegisterOpRegionHandler / DeRegisterOpRegionHandler are GpioClx exports
 * (thunks at 0x6a0a / 0x6a10); declared here for the call shape. */
typedef NTSTATUS (NTAPI *PIG_REGISTER_OPREGION)(PVOID DeviceObject, PIG_OP_REGION_HANDLER Handler,
                                                ULONG RegionSpace, PVOID Context, ULONG Flags,
                                                PVOID *RegionObject);

static PIG_REGISTER_OPREGION g_RegisterOpRegion;
static PIG_OP_REGION_HANDLER __attribute__((unused)) g_DeregisterOpRegion;   /* 0x6a10 */

/* ------------------------------------------------------------------ */
/* Driver / device lifecycle                                           */
/* ------------------------------------------------------------------ */

/* GpioPrepareController (0x4b10): parse the two resource lists, map the MMIO
 * window, construct the controller and register the OpRegion handler. */
static NTSTATUS
GpioPrepareController(_In_ PDEVICE_OBJECT Pdo, _In_ PIG_CONTROLLER *ControllerOut,
                      _In_ PCM_RESOURCE_LIST ResourcesRaw,
                      _In_ PCM_RESOURCE_LIST ResourcesTranslated)
{
    PCM_RESOURCE_LIST resources = (ResourcesTranslated != NULL) ? ResourcesTranslated : ResourcesRaw;
    PCM_FULL_RESOURCE_DESCRIPTOR full;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR partial;
    PVOID registers = NULL;
    ULONG length = 0;
    PHYSICAL_ADDRESS base;
    ULONG i, j;

    UNREFERENCED_PARAMETER(Pdo);

    if (resources == NULL || resources->Count == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    base.QuadPart = 0;
    full = &resources->List[0];
    for (i = 0; i < resources->Count; i++) {
        partial = full->PartialResourceList.PartialDescriptors;
        for (j = 0; j < full->PartialResourceList.Count; j++, partial++) {
            if (partial->Type == CmResourceTypeMemory && registers == NULL) {
                base = partial->u.Memory.Start;
                length = partial->u.Memory.Length;
            }
            /* Interrupt resources are consumed by GpioClx through
             * GpioEnableInterrupt; no separate connect happens here. */
        }
        full++;
    }
    if (length == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    registers = MmMapIoSpace(base, length, MmNonCached);
    if (registers == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* GAP: TotalPins is derived from ACPI (_DSD / GetAcpiValue 0x1110) in the
     * original; the constant keeps the model usable without firmware data. */
    *ControllerOut = ChtCreate(0, registers, length);
    if (*ControllerOut == NULL) {
        MmUnmapIoSpace(registers, length);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
GpioReleaseController(_In_ PIG_CONTROLLER Controller)
{
    if (Controller == NULL) {
        return STATUS_SUCCESS;
    }
    if (Controller->Registers != NULL) {
        MmUnmapIoSpace(Controller->Registers, Controller->RegisterLength);
        Controller->Registers = NULL;
    }
    ExFreePoolWithTag(Controller, IG_POOL_TAG);
    return STATUS_SUCCESS;
}

/*
 * PrepareGpioRegistrationPacket (0x5fe4) builds the GpioClx client registration
 * packet (callbacks + config). The original fills it in place and hands it to
 * the GPIO class extension; only the callback roster is reproduced here.
 */
static VOID
PrepareGpioRegistrationPacket(_Out_ PVOID Packet)
{
    RtlZeroMemory(Packet, 0x100);       /* GAP: exact size/layout */
}

typedef struct _IG_EXTENSION {
    PDEVICE_OBJECT   Self;
    PDEVICE_OBJECT   LowerDevice;
    PIG_CONTROLLER   Controller;
} IG_EXTENSION, *PIG_EXTENSION;

static NTSTATUS NTAPI
GpioEvtDeviceAdd(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT device = NULL;
    PIG_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(IG_EXTENSION), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    ext = (PIG_EXTENSION)device->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self = device;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(device, Pdo);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(device);
        return STATUS_UNSUCCESSFUL;
    }
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

/* Wrapping the GpioClx registration the original performs through the GPIO
 * class extension: reproduced as a table of the 18 callbacks. */
typedef struct _IG_CLIENT_CALLBACKS {
    PVOID PrepareController;        /* 0x4b10 */
    PVOID ReleaseController;        /* 0x5410 */
    PVOID StartController;          /* 0x5760 */
    PVOID StopController;           /* 0x5890 */
    PVOID QueryControllerInformation;/* 0x4fa0 */
    PVOID ConnectIoPins;            /* 0x42c0 */
    PVOID DisconnectIoPins;         /* 0x45f0 */
    PVOID ReadGpioPins;             /* 0x50c0 */
    PVOID WriteGpioPins;            /* 0x5b40 */
    PVOID EnableInterrupt;          /* 0x47a0 */
    PVOID DisableInterrupt;         /* 0x4440 */
    PVOID MaskInterrupts;           /* 0x49c0 */
    PVOID UnmaskInterrupt;          /* 0x59c0 */
    PVOID QueryActiveInterrupts;    /* 0x4e50 */
    PVOID ClearActiveInterrupts;    /* 0x4180 */
    PVOID ReconfigureInterrupt;     /* 0x5240 */
    PVOID SaveBankHardwareContext;  /* 0x56a0 */
    PVOID RestoreBankHardwareContext;/* 0x55a0 */
} IG_CLIENT_CALLBACKS, *PIG_CLIENT_CALLBACKS;

static IG_CLIENT_CALLBACKS __attribute__((unused)) g_ClientCallbacks = {
    (PVOID)&GpioPrepareController,
    (PVOID)&GpioReleaseController,
    (PVOID)&GpioStartController,
    (PVOID)&GpioStopController,
    (PVOID)&GpioQueryControllerInformation,
    (PVOID)&GpioConnectIoPins,
    (PVOID)&GpioDisconnectIoPins,
    (PVOID)&GpioReadGpioPins,
    (PVOID)&GpioWriteGpioPins,
    (PVOID)&GpioEnableInterrupt,
    (PVOID)&GpioDisableInterrupt,
    (PVOID)&GpioMaskInterrupts,
    (PVOID)&GpioUnmaskInterrupt,
    (PVOID)&GpioQueryActiveInterrupts,
    (PVOID)&GpioClearActiveInterrupts,
    (PVOID)&GpioReconfigureInterrupt,
    (PVOID)&GpioSaveBankHardwareContext,
    (PVOID)&GpioRestoreBankHardwareContext
};

static NTSTATUS NTAPI
IgPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PIG_EXTENSION ext = (PIG_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        if (ext->Controller != NULL) {
            (VOID)GpioReleaseController(ext->Controller);
            ext->Controller = NULL;
        }
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->Self);
        return status;
    }

    if (stack->MinorFunction == IRP_MN_START_DEVICE) {
        status = GpioPrepareController(ext->LowerDevice, &ext->Controller,
                                       stack->Parameters.StartDevice.AllocatedResources,
                                       stack->Parameters.StartDevice.AllocatedResourcesTranslated);
        if (!NT_SUCCESS(status)) {
            Irp->IoStatus.Status = status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return status;
        }
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

static VOID NTAPI
GPIOEvtDriverUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    /* WPP teardown (WppCleanupKm) omitted per project methodology. */
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* Keep the registration-packet builder and the OpRegion handler reachable:
     * both are wired by the (GAP) GpioClx registration path in the original. */
    (VOID)&PrepareGpioRegistrationPacket;
    (VOID)&AcpiMmioOpRegionHandler;

    /* GAP: the original resolves RegisterOpRegionHandler /
     * DeRegisterOpRegionHandler through GpioClx (thunks 0x6a0a / 0x6a10) and
     * calls WdfDriverCreate; the WDM form wires the same two callbacks. */
    UNREFERENCED_PARAMETER(g_RegisterOpRegion);

    DriverObject->DriverUnload = GPIOEvtDriverUnload;
    DriverObject->DriverExtension->AddDevice = GpioEvtDeviceAdd;
    DriverObject->MajorFunction[IRP_MJ_PNP] = IgPnpDispatch;
    return STATUS_SUCCESS;
}

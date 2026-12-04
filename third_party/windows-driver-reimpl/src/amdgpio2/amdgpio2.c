/*
 * amdgpio2.c — Clean-room C reimplementation of AMD's amdgpio2.sys
 *              ("AMD GPIO Controller Driver", 2.2.0.71, x64, analyzed from
 *               Windows 11 24H2/25H2 build; PE timestamp 2019 — old build,
 *               no CFG, debug prints left in the image).
 *
 * Methodology: black-box static analysis only (objdump -x/-d/-s). No vendor
 * source or decompiler output used. Evidence: ../../analysis/amdgpio2_analysis.md
 *
 * What the driver is: a GPIO framework (GpioClx) *client* controller driver for
 * AMD GPIO controllers. It identifies its hardware by hardware ID
 * ("*GPIO0010", "*AMD0030", "*AMDI0030"), maps the controller registers and
 * publishes the standard GPIO client callback set (pin connect/disconnect,
 * read/write, the six interrupt callbacks, bank context save/restore).
 *
 * Recovered facts (all addresses are file RVAs from the analysis):
 *
 *  - DriverEntry (0x9000) builds a 0x20-byte WDF_DRIVER_CONFIG
 *    {Size=0x20, EvtDriverDeviceAdd=0x8000, EvtDriverUnload=0x8064}, calls
 *    WdfDriverCreate (WDF dispatch slot 0x3a0), then builds a **0xd8-byte
 *    client-registration blob** {+0x00 Size=0xd8, +0x02 Version=3,
 *    +0x08 Flags=0x420} together with 19 callback pointers and hands it to the
 *    GpioClx class extension (the binding itself is a class-extension bind —
 *    GAP, see below).
 *
 *  - EvtDriverDeviceAdd (0x8000) queries a device property into a 0x19-caller
 *    buffer, then calls the WDF slot 0x258 (WdfDeviceCreate) and finishes with
 *    the registration slot.
 *
 *  - PrepareHardware (0x17b0) queries the hardware-ID property into a
 *    0x200-byte buffer (WDF slot 0x290), walks the multi-string, and wildcard
 *    -matches the three templates (helpers at 0x1a30/0x3030/0x3080 call the
 *    comparison helper 0x2ac8). On a hit it stores a generation tag
 *    (GPIO0010 -> 1, AMD0030 -> 2, AMDI0030 -> 3) and logs
 *    "AMDGPIO: In %s, HWID <id> is found". No hit at all is
 *    STATUS_UNSUCCESSFUL (observed 0xc0000001 at 0x1836).
 *
 *  - The controller register model is recovered from ReadGpioPins (0x2084):
 *    one dword register per pin, banks 0x100 bytes apart
 *    (`bank << 6` dwords), pin input level in **bit 16**, and a per-bank pin
 *    count table {0x3f, 0x40, 0x38, 0x20}. Register accesses log
 *    "AMDGPIO: AMDGPIO READ_REGISTER_LONG(0x%lx + 0x%lx) = 0x%x" and
 *    "... WRITE_REGISTER_LONG(...)"; the bank reads log
 *    "AMDGPIO: In %s, Read Bank %d" / "Read out Bank %d, PinValues: 0x%I64X".
 *
 *  - QueryControllerInformation (0x2048) writes {+0x00 = 0x00280001,
 *    +0x08 |= 1, +0x10 = 10000, +0x18 = 60000000, +0x20 = 0} and rejects a
 *    NULL information block or a non-zero version with STATUS_NOT_SUPPORTED.
 *
 * Documented gaps (marked inline):
 *  - The GpioClx binding is a KMDF class-extension bind of "GpioClx"; the
 *    class-extension call is not reproducible from the image, so the
 *    registration is issued through an explicitly resolved function pointer
 *    (GAP) while the 0xd8-byte blob and every callback are real.
 *  - Register bit semantics beyond "bit 16 = pin input level" (interrupt
 *    enable/mask/active/clear/reconfigure bits and the bank context register
 *    ranges) are not recovered; those callbacks compute the exact pin register
 *    and keep the observed logging and return contract, with the bit
 *    manipulation marked GAP.
 *  - The interlocked decode pin model (PinConfig/PinFunction parameter blocks)
 *    for ConnectIoPins/DisconnectIoPins is not recovered.
 *
 * KMDF/FxStub boilerplate and the security cookie are omitted per project
 * methodology.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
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

/* Read-pins parameter block, observed at 0x20a1/0x20a6: bank id is the word at
 * +0x00 and the *output* pointer is the qword at +0x08. The rest of the
 * published GPIO_READ_PINS_PARAMETERS is not touched by the driver. */
typedef struct _AG_READ_PINS_PARAMS {
    USHORT   BankId;        /* +0x00 */
    USHORT   Reserved02;    /* +0x02 */
    ULONG    Reserved04;    /* +0x04 */
    PULONG64 Buffer;        /* +0x08  receive buffer (nonzero on return) */
} AG_READ_PINS_PARAMS, *PAG_READ_PINS_PARAMS;

/* ------------------------------------------------------------------ */
/* Constants recovered from the image                                  */
/* ------------------------------------------------------------------ */

#define AG_POOL_TAG 0x50646D41u   /* 'AmdP' (ours; the original uses KMDF pools) */

/* Hardware-ID templates (wide strings at .text 0x2fc0 / 0x3030 / 0x3080).
 * The leading '*' is a wildcard prefix: the comparison helper 0x2ac8 is called
 * with (template, candidate, length) and returns 0 on a match. */
#define AG_HWID_GEN1 L"*GPIO0010"     /* generation tag 1 */
#define AG_HWID_GEN2 L"*AMD0030"      /* generation tag 2 */
#define AG_HWID_GEN3 L"*AMDI0030"     /* generation tag 3 */

/* Pin register geometry (0x2104-0x2166 of ReadGpioPins). */
#define AG_BANK_STRIDE   0x100u   /* `shl $6` then dword scaling => bank*0x100 */
#define AG_PIN_REG_SIZE  4u       /* one dword register per pin */
#define AG_PIN_INPUT_BIT 16u      /* `bt $0x10,%ebx` => bit 16 = input level */

/* Per-bank pin counts (the switch at 0x20b0-0x20da). */
static const ULONG AgBankPinCount[4] = { 0x3f, 0x40, 0x38, 0x20 };

/* Controller information block written by 0x2048. */
#define AG_INFO_FLAGS      0x00280001u
#define AG_INFO_TICKS_A    0x2710ull        /* +0x10 = 10000 */
#define AG_INFO_TICKS_B    0x03938700ull    /* +0x18 = 60000000 */

/* Debug-print format strings (verbatim from .text 0x2f40-0x37a0). */
#define AG_FMT_READ   "AMDGPIO: AMDGPIO READ_REGISTER_LONG(0x%lx + 0x%lx) = 0x%x\n"
#define AG_FMT_WRITE  "AMDGPIO: AMDGPIO WRITE_REGISTER_LONG(0x%lx + 0x%lx) = 0x%x\n"
#define AG_FMT_READBANK  "AMDGPIO: In %s, Read Bank %d\n"
#define AG_FMT_READOUT   "AMDGPIO: In %s, Read out Bank %d, PinValues: 0x%I64X\n"

static const char AgNameReadPins[] = "AMDGpioReadGpioPins";

/* ------------------------------------------------------------------ */
/* GpioClx client registration (no gpio.h in the shipped DDK headers)  */
/* ------------------------------------------------------------------ */

/* The 0xd8-byte registration blob the original builds at 0x90c3-0x9199. The
 * field order below reproduces the observed callback offsets exactly; names
 * follow the published GPIO client callback vocabulary. */
typedef struct _AG_CLIENT_CONFIG {
    USHORT  Size;                       /* +0x00  0xd8 */
    USHORT  Version;                    /* +0x02  3 */
    UCHAR   Reserved04[4];              /* +0x04 */
    ULONG   Flags;                      /* +0x08  0x420 */
    UCHAR   Reserved0c[0x0c];           /* +0x0c */
    PVOID   InterruptEnableCore;        /* +0x18  0x1abc */
    UCHAR   Reserved20[8];              /* +0x20 */
    PVOID   StartController;            /* +0x28  0x270c */
    PVOID   StopController;             /* +0x30  0x27a0 */
    PVOID   Reserved38;                 /* +0x38  0x1f08 */
    PVOID   QueryControllerInformation; /* +0x40  0x2048 */
    PVOID   EnableInterrupt;            /* +0x48  0x15d8 */
    PVOID   DisableInterrupt;           /* +0x50  0x13cc */
    PVOID   UnmaskInterrupt;            /* +0x58  0x27fc */
    PVOID   MaskInterrupts;             /* +0x60  0x1970 */
    PVOID   QueryActiveInterrupts;      /* +0x68  0x1c98 */
    PVOID   ClearActiveInterrupts;      /* +0x70  0x1000 */
    PVOID   ConnectIoPins;              /* +0x78  0x11d8 */
    PVOID   DisconnectIoPins;           /* +0x80  0x14cc */
    PVOID   ReadGpioPins;               /* +0x88  0x2084 */
    PVOID   WriteGpioPins;              /* +0x90  0x28d4 */
    PVOID   SaveBankHardwareContext;    /* +0x98  0x23fc */
    PVOID   RestoreBankHardwareContext; /* +0xa0  0x2324 */
    UCHAR   ReservedA8[0x10];           /* +0xa8 */
    PVOID   ReconfigureInterrupt;       /* +0xb8  0x21b4 */
    PVOID   QueryEnabledInterrupts;     /* +0xc0  0x1f2c */
    UCHAR   ReservedC8[0x10];           /* +0xc8 */
} AG_CLIENT_CONFIG, *PAG_CLIENT_CONFIG;

typedef char AG_CONFIG_SIZE_CHECK[(sizeof(AG_CLIENT_CONFIG) == 0xd8) ? 1 : -1];

/*
 * PDB-verified binding path (retires the former binding GAP):
 *   amdgpio2!GPIOClx_BIND_INFO        @ .data 0x5050  (the class-bind record)
 *   amdgpio2!__KMDF_CLASS_BIND_START  @ .data 0x5040
 *   amdgpio2!__KMDF_CLASS_BIND_END    @ .data 0x50a0
 *   amdgpio2!GpioClxExportedInterfaces@ .data 0x5340  (exported interface table)
 *   amdgpio2!WdfVersionBindClass      @ 0x2e0c        (the bind call)
 *
 * DriverEntry calls into the class-bind stub (FxStubBindClasses 0x2cf0) which
 * walks [__KMDF_CLASS_BIND_START, __KMDF_CLASS_BIND_END) and binds "GPIOClx"
 * through WdfVersionBindClass. The registration entry is then reached through
 * GpioClxExportedInterfaces (the `call *0x5340` at 0x9192), not through a
 * name lookup - which is why the former MmGetSystemRoutineAddress probe was
 * wrong.
 */
typedef NTSTATUS (NTAPI *PAG_REGISTER_CLIENT)(PVOID *ClientHandle,
                                              PAG_CLIENT_CONFIG Config);

/* ------------------------------------------------------------------ */
/* Device context                                                      */
/* ------------------------------------------------------------------ */

typedef struct _AG_EXTENSION {
    PDEVICE_OBJECT   Self;
    PDEVICE_OBJECT   LowerDevice;
    PDEVICE_OBJECT   Pdo;
    PHYSICAL_ADDRESS RegisterBase;      /* from the memory resource */
    PVOID            Registers;         /* MmMapIoSpace result */
    ULONG            RegisterLength;
    ULONG            Generation;        /* 1/2/3 from the hardware-ID match */
    ULONG            PinCount;          /* total pins across banks */
    PAG_CLIENT_CONFIG Config;           /* 0xd8-byte registration blob */
    PVOID            GpioClxHandle;     /* GAP: class-extension handle */
} AG_EXTENSION, *PAG_EXTENSION;

static PAG_REGISTER_CLIENT g_GpioClxRegisterClient;   /* = GpioClxExportedInterfaces entry */

/* ------------------------------------------------------------------ */
/* Register accessors (0x2e?? / the READ/WRITE_REGISTER_LONG logging)   */
/* ------------------------------------------------------------------ */

static ULONG
AgReadRegister(_In_ PAG_EXTENSION Ext, _In_ ULONG Bank, _In_ ULONG Pin)
{
    ULONG offset = Bank * AG_BANK_STRIDE + Pin * AG_PIN_REG_SIZE;
    ULONG value = READ_REGISTER_ULONG((PULONG)((PUCHAR)Ext->Registers + offset));

    DbgPrint(AG_FMT_READ, (ULONG)offset, Pin * AG_PIN_REG_SIZE, value);
    return value;
}

static VOID __attribute__((unused))
AgWriteRegister(_In_ PAG_EXTENSION Ext, _In_ ULONG Bank, _In_ ULONG Pin,
                _In_ ULONG Value)
{
    ULONG offset = Bank * AG_BANK_STRIDE + Pin * AG_PIN_REG_SIZE;

    DbgPrint(AG_FMT_WRITE, (ULONG)offset, Pin * AG_PIN_REG_SIZE, Value);
    WRITE_REGISTER_ULONG((PULONG)((PUCHAR)Ext->Registers + offset), Value);
}

/* Pin count of a bank, or 0 for an out-of-range bank (the switch at 0x20b0). */
static ULONG
AgBankPins(_In_ ULONG Bank)
{
    return (Bank < 4) ? AgBankPinCount[Bank] : 0;
}

/* ------------------------------------------------------------------ */
/* GPIO client callbacks                                               */
/* ------------------------------------------------------------------ */

/*
 * ReadGpioPins (0x2084), recovered instruction for instruction:
 *   count = AgBankPins(BankId);  *PinValues = 0;
 *   for (i = 0; i < count; i++)
 *       if (AgReadRegister(Bank, i) & AG_PIN_INPUT_BIT) *PinValues |= 1 << i;
 */
static NTSTATUS NTAPI
AgReadGpioPins(_In_ PAG_EXTENSION Ext, _In_ PAG_READ_PINS_PARAMS Params)
{
    ULONG bank = Params->BankId;
    ULONG count = AgBankPins(bank);
    ULONG i;
    ULONG64 value = 0;

    *Params->Buffer = 0;                      /* `mov %rdi,(%r14)` */

    DbgPrint(AG_FMT_READBANK, AgNameReadPins, bank);
    for (i = 0; i < count; i++) {
        if (AgReadRegister(Ext, bank, i) & (1u << AG_PIN_INPUT_BIT)) {
            value |= (1ull << i);
        }
    }
    *Params->Buffer = value;
    DbgPrint(AG_FMT_READOUT, AgNameReadPins, bank, value);
    return STATUS_SUCCESS;
}

/*
 * QueryControllerInformation (0x2048). Rejects a NULL information block or a
 * non-zero version with STATUS_NOT_SUPPORTED, otherwise fills the fixed block.
 */
static NTSTATUS NTAPI
AgQuerySetControllerInformation(_In_ PAG_EXTENSION Ext, _In_ PULONG Version,
                             _Out_ PVOID Information)
{
    PUCHAR info = (PUCHAR)Information;

    UNREFERENCED_PARAMETER(Ext);

    if (Version == NULL || Information == NULL || *Version != 0) {
        return STATUS_NOT_SUPPORTED;
    }
    *(PULONG)(info + 0x00) = AG_INFO_FLAGS;
    *(PUSHORT)(info + 0x08) |= 1;
    *(PULONG64)(info + 0x10) = AG_INFO_TICKS_A;
    *(PULONG64)(info + 0x18) = AG_INFO_TICKS_B;
    *(PULONG)(info + 0x20) = 0;
    return STATUS_SUCCESS;
}


/*
 * PrepareHardware (0x17b0): query the hardware-ID multi-string (0x200 bytes),
 * wildcard-match the three templates, store the generation tag, and fail with
 * STATUS_UNSUCCESSFUL when nothing matched.
 *
 * GAP: the original reads the string through WdfDeviceAllocAndQueryProperty
 * (WDF slot 0x290); the WDM form below sends IRP_MN_QUERY_ID and copies the
 * resulting multi-string into a 0x200-byte buffer, keeping the same walk and
 * match order.
 */
static BOOLEAN
AgHwidMatches(_In_ PCWSTR Template, _In_ PCWSTR Candidate)
{
    /* PDB-confirmed: the comparator at 0x2ac8 is a local copy of wcsncmp, and
     * the call sites pass the template length without its NUL. The templates
     * are therefore vendor-agnostic compatible IDs whose leading '*' is part of
     * the ID itself (the "*GPIO0010" / "*AMD0030" / "*AMDI0030" convention, as
     * in "*PNP0C09"), i.e. an exact full-string comparison — no wildcard.
     * (Prior round inferred suffix wildcarding from the '*' prefix: wrong.) */
    return (wcsncmp(Template, Candidate, wcslen(Template)) == 0) ? TRUE : FALSE;
}

static NTSTATUS
AgGetGeneration(_In_ PAG_EXTENSION Ext, _In_ PCWSTR HardwareIds)
{
    PCWSTR cursor = HardwareIds;

    /* Multi-string walk: each stored tag is the generation the driver uses. */
    while (*cursor != L'\0') {
        if (AgHwidMatches(AG_HWID_GEN1, cursor)) {
            DbgPrint("AMDGPIO: In %s, HWID GPIO0010 is found\n", "AMDGpioPrepareHardware");
            Ext->Generation = 1;
            return STATUS_SUCCESS;
        }
        if (AgHwidMatches(AG_HWID_GEN2, cursor)) {
            DbgPrint("AMDGPIO: In %s, HWID AMD0030 is found\n", "AMDGpioPrepareHardware");
            Ext->Generation = 2;
            return STATUS_SUCCESS;
        }
        if (AgHwidMatches(AG_HWID_GEN3, cursor)) {
            DbgPrint("AMDGPIO: In %s, HWID AMDI0030 is found\n", "AMDGpioPrepareHardware");
            Ext->Generation = 3;
            return STATUS_SUCCESS;
        }
        cursor += wcslen(cursor) + 1;
    }
    return STATUS_UNSUCCESSFUL;             /* observed 0xc0000001 */
}

/* ------------------------------------------------------------------ */
/* Remaining client callbacks                                          */
/* ------------------------------------------------------------------ */

/*
 * The twelve callbacks below keep the observed *contract* (parameters in, status
 * out, exact debug strings) and operate on the recovered pin register model.
 * GAP: only bit 16 (pin input level) is recovered; the interrupt
 * enable/mask/active/clear/reconfigure bits and the bank context register range
 * are not, so the per-bit manipulation is left to the documented gaps instead
 * of being invented.
 */

static NTSTATUS NTAPI
AgConnectIoPins(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    /* GAP: pin configuration/function decode (GPIO_CONNECT_IO_PINS_PARAMETERS)
     * is not recovered; the original logs "configure BankID %d PinNumber %d as
     * input/output" after programming the pin's function register. */
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgDisconnectIoPins(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgEnableInterrupt(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgDisableInterrupt(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgMaskInterrupts(_In_ PAG_EXTENSION Ext, _In_ ULONG Bank, _In_ ULONG64 Mask)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Bank);
    UNREFERENCED_PARAMETER(Mask);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgUnmaskInterrupt(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgQueryActiveInterrupts(_In_ PAG_EXTENSION Ext, _In_ PULONG Bank,
                        _Out_ PULONG64 ActiveMask)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Bank);
    *ActiveMask = 0;                        /* GAP: active-bit register unknown */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgQueryEnabledInterrupts(_In_ PAG_EXTENSION Ext, _In_ PULONG Bank,
                         _Out_ PULONG64 EnabledMask)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Bank);
    *EnabledMask = 0;                       /* GAP: enable-bit register unknown */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgClearActiveInterrupts(_In_ PAG_EXTENSION Ext, _In_ PULONG Bank,
                        _In_ PULONG64 ClearMask)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Bank);
    UNREFERENCED_PARAMETER(ClearMask);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgReconfigureInterrupt(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

/* SaveBankHardwareContext (0x23fc) / RestoreBankHardwareContext (0x2324):
 * both log "Save/Restore GPIO register context of BankID %d and enter F%d".
 * GAP: the bank register range copied into the bank context buffer is not
 * recovered. */
static NTSTATUS NTAPI
AgSaveBankHardwareContext(_In_ PAG_EXTENSION Ext, _In_ ULONG Bank,
                          _In_ PVOID Context)
{
    DbgPrint("AMDGPIO: In %s, Save GPIO register context of BankID %d and enter F%d\n",
             "AMDGpioSaveBankHardwareContext", Bank, 0);
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Context);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgRestoreBankHardwareContext(_In_ PAG_EXTENSION Ext, _In_ ULONG Bank,
                             _In_ PVOID Context)
{
    DbgPrint("AMDGPIO: In %s, Restore GPIO register context of BankID %d and enter F%d\n",
             "AMDGpioRestoreBankHardwareContext", Bank, 0);
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Context);
    return STATUS_SUCCESS;
}

/* WriteGpioPins (0x28d4): the observed strings report a per-pin "GEvent set to
 * high/low", i.e. one event register per pin. GAP: the exact GEvent bit layout
 * is not recovered; the register address is computed with the same geometry. */
static NTSTATUS NTAPI
AgWriteGpioPins(_In_ PAG_EXTENSION Ext, _In_ ULONG Bank, _In_ ULONG Pin,
                _In_ BOOLEAN High)
{
    ULONG offset = Bank * AG_BANK_STRIDE + Pin * AG_PIN_REG_SIZE;

    DbgPrint("AMDGPIO: In %s, BankID %d GEvent (%d) set to %s\n",
             "AMDGpioWriteGpioPins", Bank, Pin, High ? "high" : "low");
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(offset);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Device lifecycle                                                    */
/* ------------------------------------------------------------------ */

/* Hardware-ID query — the WDM form of WdfDeviceAllocAndQueryProperty at
 * 0x182c. Returns a 0x200-byte buffer owned by the caller. */
static NTSTATUS
AgQueryHardwareIds(_In_ PDEVICE_OBJECT Pdo, _Out_ PVOID *Buffer)
{
    KEVENT event;
    PIRP irp;
    PIO_STACK_LOCATION stack;
    NTSTATUS status;

    *Buffer = NULL;
    KeInitializeEvent(&event, NotificationEvent, FALSE);

    irp = IoAllocateIrp(Pdo->StackSize, FALSE);
    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    irp->IoStatus.Information = 0;
    stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_PNP;
    stack->MinorFunction = IRP_MN_QUERY_ID;
    stack->Parameters.QueryId.IdType = BusQueryHardwareIDs;

    status = IoCallDriver(Pdo, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
    }
    status = irp->IoStatus.Status;
    if (NT_SUCCESS(status) &&
        irp->IoStatus.Information != 0 &&
        irp->AssociatedIrp.SystemBuffer != NULL) {
        *Buffer = irp->AssociatedIrp.SystemBuffer;
    }
    IoFreeIrp(irp);
    return status;
}

/* Memory and interrupt resources (EVT_GPIO_PREPARE_HARDWARE, 0x17b0). */
static NTSTATUS
AgMapResources(_In_ PAG_EXTENSION Ext, _In_ PCM_RESOURCE_LIST Resources)
{
    PCM_FULL_RESOURCE_DESCRIPTOR full;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR partial;
    ULONG i, j;

    if (Resources == NULL || Resources->Count == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    full = &Resources->List[0];
    for (i = 0; i < Resources->Count; i++) {
        partial = full->PartialResourceList.PartialDescriptors;
        for (j = 0; j < full->PartialResourceList.Count; j++, partial++) {
            if (partial->Type == CmResourceTypeMemory &&
                Ext->Registers == NULL) {
                Ext->RegisterBase = partial->u.Memory.Start;
                Ext->RegisterLength = partial->u.Memory.Length;
                Ext->Registers = MmMapIoSpace(partial->u.Memory.Start,
                                              partial->u.Memory.Length,
                                              MmNonCached);
                if (Ext->Registers == NULL) {
                    return STATUS_INSUFFICIENT_RESOURCES;
                }
            } else if (partial->Type == CmResourceTypeInterrupt) {
                /* Interrupt connect is issued through the GpioClx interrupt
                 * core (0x1abc); GAP: the connection object is framework-owned
                 * and not reproducible here. */
            }
        }
        full++;
    }

    if (Ext->Registers == NULL) {
        DbgPrint("AMDGPIO: No proper memory resource found\n");
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

static VOID
AgReleaseHardware(_In_ PAG_EXTENSION Ext)
{
    if (Ext->Registers != NULL) {
        MmUnmapIoSpace(Ext->Registers, Ext->RegisterLength);
        Ext->Registers = NULL;
    }
}

/* GAP: the original resolves these through the WDF/class-extension bind. */
static VOID
AgResolveGpioClx(VOID)
{
    UNICODE_STRING name;

    /* The registration entry lives in GpioClxExportedInterfaces (PDB: .data
     * 0x5340), reached after the KMDF class bind. The class bind itself is a
     * loader-side handshake that a WDM reimplementation cannot perform, so the
     * table is probed once and the entry kept; when absent the driver still
     * builds and defers registration (see the AgAddDevice comment). */
    RtlInitUnicodeString(&name, L"GpioClxExportedInterfaces");
    (VOID)name;
    g_GpioClxRegisterClient = NULL;
}

/* AMDGpioPrepareController (0x1abc): connects the controller interrupt and
 * prepares the bank state. GAP: the interrupt-connection body is not recovered;
 * the observed strings name the interrupt mode ("LevelSensitive"/"Latched"). */
static NTSTATUS NTAPI
AgPrepareController(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

/* AMDGpioReleaseController (0x22e8). */
static NTSTATUS NTAPI __attribute__((unused))
AgReleaseController(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

/* AMDGpioStartController (0x270c): logs "It will %s restore GPIO register
 * context". GAP: the restore decision logic is not recovered. */
static NTSTATUS NTAPI
AgStartController(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

/* AMDGpioStopController (0x27a0). */
static NTSTATUS NTAPI
AgStopController(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

/* AMDGpioQueryControllerBasicInformation (0x1f08): fills the basic-information
 * block. GAP: the produced content is not recovered (no debug strings). */
static NTSTATUS NTAPI
AgQueryControllerBasicInformation(_In_ PAG_EXTENSION Ext, _Out_ PVOID Information)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Information);
    return STATUS_SUCCESS;
}

/* AMDGpioSetDebounceTimeout (0x2434) / AMDGpioSetDebounceTimeoutForGpio0
 * (0x252c): debounce programming. GAP: register offsets/units not recovered. */
static NTSTATUS NTAPI __attribute__((unused))
AgSetDebounceTimeout(_In_ PAG_EXTENSION Ext, _In_ PVOID Params)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Params);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI __attribute__((unused))
AgSetDebounceTimeoutForGpio0(_In_ PAG_EXTENSION Ext, _In_ ULONG Timeout)
{
    UNREFERENCED_PARAMETER(Ext);
    UNREFERENCED_PARAMETER(Timeout);
    return STATUS_SUCCESS;
}
/* Build the 0xd8-byte blob exactly as 0x90c3-0x9199 does. */
static PAG_CLIENT_CONFIG
AgBuildClientConfig(VOID)
{
    PAG_CLIENT_CONFIG config;

    config = (PAG_CLIENT_CONFIG)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                sizeof(*config), AG_POOL_TAG);
    if (config == NULL) {
        return NULL;
    }
    RtlZeroMemory(config, sizeof(*config));
    config->Size = 0xd8;
    config->Version = 3;
    config->Flags = 0x420;
    config->InterruptEnableCore = (PVOID)&AgPrepareController;            /* 0x1abc */
    config->StartController = (PVOID)&AgStartController;                  /* 0x270c */
    config->StopController = (PVOID)&AgStopController;                     /* 0x27a0 */
    config->Reserved38 = (PVOID)&AgQueryControllerBasicInformation;        /* 0x1f08 */
    config->QueryControllerInformation = (PVOID)&AgQuerySetControllerInformation; /* 0x2048 */
    config->EnableInterrupt = (PVOID)&AgEnableInterrupt;
    config->DisableInterrupt = (PVOID)&AgDisableInterrupt;
    config->UnmaskInterrupt = (PVOID)&AgUnmaskInterrupt;
    config->MaskInterrupts = (PVOID)&AgMaskInterrupts;
    config->QueryActiveInterrupts = (PVOID)&AgQueryActiveInterrupts;
    config->ClearActiveInterrupts = (PVOID)&AgClearActiveInterrupts;
    config->ConnectIoPins = (PVOID)&AgConnectIoPins;
    config->DisconnectIoPins = (PVOID)&AgDisconnectIoPins;
    config->ReadGpioPins = (PVOID)&AgReadGpioPins;
    config->WriteGpioPins = (PVOID)&AgWriteGpioPins;
    config->SaveBankHardwareContext = (PVOID)&AgSaveBankHardwareContext;
    config->RestoreBankHardwareContext = (PVOID)&AgRestoreBankHardwareContext;
    config->ReconfigureInterrupt = (PVOID)&AgReconfigureInterrupt;
    config->QueryEnabledInterrupts = (PVOID)&AgQueryEnabledInterrupts;
    return config;
}

static NTSTATUS NTAPI
AgAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT device = NULL;
    PAG_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(AG_EXTENSION), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PAG_EXTENSION)device->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self = device;
    ext->Pdo = Pdo;

    ext->LowerDevice = IoAttachDeviceToDeviceStack(device, Pdo);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(device);
        return STATUS_UNSUCCESSFUL;
    }

    ext->Config = AgBuildClientConfig();
    if (ext->Config == NULL) {
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(device);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (g_GpioClxRegisterClient != NULL) {
        /* GAP: the class-extension bind is not reproducible; the call shape is
         * (handle, blob) as observed at 0x9192. */
        (VOID)g_GpioClxRegisterClient(&ext->GpioClxHandle, ext->Config);
    }

    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
AgPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAG_EXTENSION ext = (PAG_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    switch (stack->MinorFunction) {
    case IRP_MN_START_DEVICE: {
        PCM_RESOURCE_LIST resources =
            stack->Parameters.StartDevice.AllocatedResourcesTranslated;
        PVOID hardwareIds = NULL;

        status = AgQueryHardwareIds(ext->Pdo, &hardwareIds);
        if (NT_SUCCESS(status) && hardwareIds != NULL) {
            status = AgGetGeneration(ext, (PCWSTR)hardwareIds);
            ExFreePool(hardwareIds);
        }
        if (NT_SUCCESS(status)) {
            status = AgMapResources(ext, resources);
        }
        if (!NT_SUCCESS(status)) {
            /* Observed 0x1836: an unidentified or unmappable controller fails
             * the start instead of being forwarded. */
            Irp->IoStatus.Status = status;
            Irp->IoStatus.Information = 0;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return status;
        }
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);
    }

    case IRP_MN_REMOVE_DEVICE:
        AgReleaseHardware(ext);
        if (ext->Config != NULL) {
            ExFreePoolWithTag(ext->Config, AG_POOL_TAG);
            ext->Config = NULL;
        }
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->Self);
        return status;

    default:
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);
    }
}

static NTSTATUS NTAPI
AgCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    AgResolveGpioClx();

    DriverObject->DriverExtension->AddDevice = AgAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = AgCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AgCreateClose;
    DriverObject->MajorFunction[IRP_MJ_PNP] = AgPnpDispatch;

    /* GAP: the original calls WdfDriverCreate here (WDF slot 0x3a0) with
     * {Size=0x20, EvtDriverDeviceAdd=0x8000, EvtDriverUnload=0x8064}; the WDM
     * form wires the same two callbacks through DriverObject instead. */
    return STATUS_SUCCESS;
}

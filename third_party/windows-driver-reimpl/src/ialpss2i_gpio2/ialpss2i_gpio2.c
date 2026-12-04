/*
 * ialpss2i_gpio2.c — Clean-room C reimplementation of Intel's
 *                     iaLPSS2i_GPIO2.sys ("Intel(R) Serial IO GPIO Driver v2",
 *                     30.100.1816.3)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Intel(R) Serial IO GPIO Driver v2"; vendor Intel;
 *    version 30.100.1816.3 - Intel's own numbering, not Windows 10.x; two DLLs -
 *    ntoskrnl and WDFLDR. The string table holds NOTHING but the version resource.
 * 2. This is the second generation of the driver already done in this project as
 *    ialpssi_gpio. LPSS is Intel's Low Power Subsystem; 2i is the second generation
 *    (Skylake and later, against the first generation's Bay Trail) and GPIO2 is the
 *    second revision of the controller.
 * 3. Serial IO moved the traditional south-bridge low-speed interfaces - I2C, SPI,
 *    UART, GPIO - into fixed-function blocks inside the PCH, enumerated by ACPI and
 *    controlled through PCI configuration space. This driver owns the GPIO block: each
 *    controller has a number of pads that can be input or output, pulled up or down,
 *    and can trigger interrupts. It exposes them through the Windows GPIO framework
 *    (GpioClx) so that the GpioInt and GpioIo resources in ACPI become usable by other
 *    devices.
 * 4. That explains the empty string table: a GPIO controller has no configuration
 *    surface, because every pad's purpose is declared in ACPI. Compare with the other
 *    resource-declared drivers in this project - pciidex takes its offsets from the
 *    registry and PCI config space, usbhub from USB descriptors, bthhfenum from SDP.
 *    Drivers whose resources come from firmware tend to have almost no strings.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The GPIO register layout.
 *  - Where the pin-mux table comes from.
 *  - How the interrupts are mapped.
 *  - GpioClx version compatibility.
 *  - How generation 1 and 2 differ.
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

#define IG_POOL_TAG 0x32706769u   /* 'igp2' */
#define IG_MAX_PINS 32

/* A pad's function: GPIO, or handed to one of the serial engines. */
typedef enum _IG_PIN_FUNCTION {
    IgFuncGpio = 0,
    IgFuncI2c,
    IgFuncSpi,
    IgFuncUart,
    IgFuncReserved
} IG_PIN_FUNCTION;

typedef enum _IG_PIN_DIRECTION {
    IgDirIn = 0,
    IgDirOut
} IG_PIN_DIRECTION;

/* One pad. Everything here comes from ACPI; the driver only executes. */
typedef struct _IG_PIN {
    ULONG               PinNumber;
    IG_PIN_FUNCTION     Function;
    IG_PIN_DIRECTION    Direction;
    BOOLEAN             Level;          /* output value, or last input sample */
    BOOLEAN             PullUp;
    BOOLEAN             PullDown;
    BOOLEAN             InterruptEnabled;
    ULONG               InterruptVector;
} IG_PIN, *PIG_PIN;

typedef struct _IG_CONTROLLER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IG_PIN          Pins[IG_MAX_PINS];
    ULONG           PinCount;
    ULONG           InterruptCount;
    ULONG           MuxRefusals;        /* writes to a pin owned by I2C/SPI */
    BOOLEAN         Initialized;
    EX_RUNDOWN_REF  Rundown;
} IG_CONTROLLER, *PIG_CONTROLLER;

static IG_CONTROLLER g_Ig;

/* ------------------------------------------------------------------ */
/* Pin setup                                                         */
/* ------------------------------------------------------------------ */

/*
 * A controller's pads arrive configured by ACPI. Pads that serve I2C, SPI or UART are
 * recorded as such, and a GPIO write to one of them must be refused rather than
 * silently corrupting the serial engine's traffic.
 * GAP: the ACPI _DSD parse that supplies all of this.
 */
static NTSTATUS
IgAddPin(_Inout_ PIG_CONTROLLER State, _In_ ULONG PinNumber, _In_ IG_PIN_FUNCTION Function,
         _In_ BOOLEAN PullUp, _In_ BOOLEAN PullDown)
{
    KIRQL irql;
    PIG_PIN pin;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PinCount >= IG_MAX_PINS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    pin = &State->Pins[State->PinCount++];
    RtlZeroMemory(pin, sizeof(*pin));
    pin->PinNumber = PinNumber;
    pin->Function = Function;
    pin->Direction = IgDirIn;
    pin->PullUp = PullUp;
    pin->PullDown = PullDown;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* GPIO operations                                                   */
/* ------------------------------------------------------------------ */

/*
 * Only a pad whose function is GPIO may be driven. This check is the difference between
 * a working touchpad and an I2C bus that mysteriously stops responding.
 */
static NTSTATUS
IgWritePin(_Inout_ PIG_CONTROLLER State, _In_ ULONG PinNumber, _In_ BOOLEAN Level)
{
    ULONG i;

    for (i = 0; i < State->PinCount; i++) {
        PIG_PIN pin = &State->Pins[i];

        if (pin->PinNumber != PinNumber) {
            continue;
        }
        if (pin->Function != IgFuncGpio) {
            State->MuxRefusals++;
            return STATUS_INVALID_PARAMETER;    /* owned by a serial engine */
        }
        if (pin->Direction != IgDirOut) {
            return STATUS_INVALID_PARAMETER;    /* input pin */
        }
        pin->Level = Level;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS
IgReadPin(_In_ PIG_CONTROLLER State, _In_ ULONG PinNumber, _Out_ PBOOLEAN Level)
{
    ULONG i;

    for (i = 0; i < State->PinCount; i++) {
        PIG_PIN pin = &State->Pins[i];

        if (pin->PinNumber != PinNumber) {
            continue;
        }
        if (pin->Function != IgFuncGpio) {
            State->MuxRefusals++;
            return STATUS_INVALID_PARAMETER;
        }
        *Level = pin->Level;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Interrupts                                                        */
/* ------------------------------------------------------------------ */

/*
 * A GpioInt resource in ACPI names a pin and a trigger mode. The controller has to turn
 * that into a Windows interrupt so that the consuming device - a touchpad, an accelerometer
 * - gets its ISR called.
 * GAP: the interrupt register programming and the vector allocation.
 */
static NTSTATUS
IgEnableInterrupt(_Inout_ PIG_CONTROLLER State, _In_ ULONG PinNumber, _In_ ULONG Vector)
{
    ULONG i;

    for (i = 0; i < State->PinCount; i++) {
        PIG_PIN pin = &State->Pins[i];

        if (pin->PinNumber != PinNumber) {
            continue;
        }
        if (pin->Function != IgFuncGpio) {
            return STATUS_INVALID_PARAMETER;
        }
        pin->InterruptEnabled = TRUE;
        pin->InterruptVector = Vector;
        State->InterruptCount++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
IgPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    BOOLEAN level = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ig, sizeof(g_Ig));
    KeInitializeSpinLock(&g_Ig.Lock);
    ExInitializeRundownProtection(&g_Ig.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ig.Self = deviceObject;

    /* A typical Skylake-era pad set: two GPIO pads and one owned by I2C. */
    (VOID)IgAddPin(&g_Ig, 0, IgFuncGpio, FALSE, TRUE);
    (VOID)IgAddPin(&g_Ig, 1, IgFuncGpio, TRUE, FALSE);
    (VOID)IgAddPin(&g_Ig, 2, IgFuncI2c, FALSE, FALSE);
    g_Ig.Pins[0].Direction = IgDirOut;
    g_Ig.Initialized = TRUE;

    (VOID)IgWritePin(&g_Ig, 0, TRUE);
    (VOID)IgReadPin(&g_Ig, 1, &level);
    (VOID)IgWritePin(&g_Ig, 2, TRUE);       /* refused: owned by I2C */
    (VOID)IgEnableInterrupt(&g_Ig, 1, 0x30);

    /* GpioClx registration is a GAP: gpioclx.h is not in this header set, so the
     * client registration is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IgPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IgPassThrough;
    return STATUS_SUCCESS;
}
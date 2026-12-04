/*
 * compositebus.c — Clean-room C reimplementation of Microsoft's compositebus.sys
 *                   ("Multi-Transport Composite Bus Enumerator")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Multi-Transport Composite Bus Enumerator"; two DLLs -
 *    ntoskrnl and WDFLDR (KMDF). Strings: one device interface guid,
 *    {CB05F5DF-AAA0-4D95-853C-0BB864CE0C0F}, and "Composite (Multi-Transport)
 *    Device".
 * 2. What it does: modern peripherals - a USB headset, a printer, a combination
 *    keyboard - present SEVERAL FUNCTIONS from one physical device. Driving them as
 *    one device means one function's failure takes the others down with it.
 *    CompositeBus therefore acts as a VIRTUAL BUS: the real device is the bus
 *    instance and each function gets its own child PDO with its own driver. The
 *    headset's audio and its microphone become two independent stacks that can be
 *    powered down separately.
 * 3. "Multi-Transport" is the part that distinguishes it from usbccgp. The generic
 *    USB parent handles a composite device whose functions ALL live on USB. This
 *    enumerator exists for composite devices whose functions may sit on DIFFERENT
 *    transports - control over USB, audio over Bluetooth, and so on - so a
 *    single-transport parent cannot express the topology.
 * 4. Compare with the enumerators this project has already done: usbccgp (functions
 *    of a USB composite device), swenum (software-enumerated devices), umpass/umbus
 *    (devices declared from user mode). compositebus is the one that crosses
 *    transports.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The composite device description structure.
 *  - How functions map onto transports.
 *  - The hardware-id construction for the child PDOs.
 *  - How per-function power management is implemented.
 *  - When to use this rather than usbccgp.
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

#define CB_POOL_TAG 0x75627363u   /* 'csbu' */
#define CB_MAX_FUNCTIONS 8

/* Observed strings. */
static const WCHAR g_InterfaceGuidText[] = L"{CB05F5DF-AAA0-4D95-853C-0BB864CE0C0F}";
static const WCHAR g_DeviceDescription[] = L"Composite (Multi-Transport) Device";

/* The transports a function may sit on. This is the "multi" in multi-transport. */
typedef enum _CB_TRANSPORT {
    CbTransportUsb = 0,
    CbTransportBluetooth,
    CbTransportI2c,
    CbTransportOther
} CB_TRANSPORT;

typedef enum _CB_FUNCTION_STATE {
    CbFunctionOff = 0,
    CbFunctionOn,
    CbFunctionFailed
} CB_FUNCTION_STATE;

/* One function of the composite device: its own child stack. */
typedef struct _CB_FUNCTION {
    ULONG               FunctionIndex;
    CB_TRANSPORT        Transport;
    CB_FUNCTION_STATE   State;
    PDEVICE_OBJECT      Pdo;
    WCHAR               FunctionId[32];
    BOOLEAN             Present;
} CB_FUNCTION, *PCB_FUNCTION;

typedef struct _CB_STATE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  ParentDevice;
    KSPIN_LOCK      Lock;
    CB_FUNCTION     Functions[CB_MAX_FUNCTIONS];
    ULONG           FunctionCount;
    ULONG           TransportMask;      /* which transports are in use */
    ULONG           FailedFunctions;
    EX_RUNDOWN_REF  Rundown;
} CB_STATE, *PCB_STATE;

static CB_STATE g_Cb;

/* ------------------------------------------------------------------ */
/* Functions                                                         */
/* ------------------------------------------------------------------ */

/*
 * Each function becomes a PDO. Note the power consequence: because each is its own
 * stack, a function that is idle can be powered down while the others keep working -
 * which is exactly what a single-device driver could not do.
 * GAP: WdfPdoInitAllocate and the hardware id derived from FunctionId.
 */
static NTSTATUS
CbAddFunction(_Inout_ PCB_STATE State, _In_ ULONG FunctionIndex, _In_ CB_TRANSPORT Transport,
              _In_ PCWSTR FunctionId)
{
    KIRQL irql;
    PCB_FUNCTION function;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FunctionCount >= CB_MAX_FUNCTIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    function = &State->Functions[State->FunctionCount++];
    RtlZeroMemory(function, sizeof(*function));
    function->FunctionIndex = FunctionIndex;
    function->Transport = Transport;
    function->State = CbFunctionOn;
    for (i = 0; i < 31 && FunctionId[i] != L'\0'; i++) {
        function->FunctionId[i] = FunctionId[i];
    }
    function->Present = TRUE;
    State->TransportMask |= (1u << (ULONG)Transport);
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_DeviceDescription;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Per-function power                                                */
/* ------------------------------------------------------------------ */

/*
 * Turning one function off must not disturb the others. That is the whole point of
 * enumerating them separately.
 */
static NTSTATUS
CbSetFunctionPower(_Inout_ PCB_STATE State, _In_ ULONG FunctionIndex, _In_ BOOLEAN On)
{
    PCB_FUNCTION function = NULL;
    ULONG i;

    for (i = 0; i < State->FunctionCount; i++) {
        if (State->Functions[i].FunctionIndex == FunctionIndex) {
            function = &State->Functions[i];
            break;
        }
    }
    if (function == NULL || !function->Present) {
        return STATUS_INVALID_PARAMETER;
    }
    if (function->State == CbFunctionFailed) {
        return STATUS_UNSUCCESSFUL;     /* a failed function stays failed */
    }

    function->State = On ? CbFunctionOn : CbFunctionOff;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Transport bookkeeping                                             */
/* ------------------------------------------------------------------ */

/*
 * More than one bit in the mask is what makes this bus different from usbccgp: the
 * functions of one composite device sit on more than one transport.
 */
static BOOLEAN
CbIsMultiTransport(_In_ PCB_STATE State)
{
    ULONG mask = State->TransportMask;
    ULONG bits = 0;

    while (mask != 0) {
        bits += (mask & 1);
        mask >>= 1;
    }
    return (bits > 1) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Cb, sizeof(g_Cb));
    KeInitializeSpinLock(&g_Cb.Lock);
    ExInitializeRundownProtection(&g_Cb.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cb.Self = deviceObject;

    /* A headset whose control path is USB and whose audio path is Bluetooth: the
     * exact case a single-transport parent cannot express. */
    (VOID)CbAddFunction(&g_Cb, 0, CbTransportUsb, L"CONTROL");
    (VOID)CbAddFunction(&g_Cb, 1, CbTransportBluetooth, L"AUDIO");
    (VOID)CbSetFunctionPower(&g_Cb, 1, FALSE);
    (VOID)CbIsMultiTransport(&g_Cb);

    (VOID)g_InterfaceGuidText;
    /* KMDF registration is a GAP: wdf.h is not in this header set, so
     * WdfDriverCreate / WdfDeviceCreate / WdfPdoInitAllocate are recorded rather
     * than approximated. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CbPassThrough;
    return STATUS_SUCCESS;
}
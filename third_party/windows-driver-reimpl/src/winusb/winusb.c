/*
 * winusb.c — Clean-room C reimplementation of Microsoft's winusb.sys
 *             ("Windows WinUSB Class Driver", 140 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows WinUSB Class Driver"; five DLLs - ntoskrnl, HAL, USBD, WppRecorder and WDFLDR.
 * 2. WinUSB exists so that a USB device can be used WITHOUT a vendor driver: the firmware declares a WinUSB compatible id,
 *    Windows binds this driver, and the application talks through the WinUsb_* API. That turns "one driver per device"
 *    into "one generic driver plus a protocol in the application" - one of the biggest simplifications in the whole
 *    driver ecosystem.
 * 3. DeviceInterfaceGUIDs and DeviceInterfaceGUID both appear, singular and plural. A USB device has no file name, so an
 *    application can only find it by interface guid; the plural form exists because the first version assumed one
 *    interface per device and composite devices broke that assumption.
 * 4. ResetPortEnabled and CyclePortEnabled are the recovery paths. USB devices do brick: firmware crashes, the device
 *    stops answering, and only a port reset - or cutting power - brings it back. Giving the driver a last-resort recovery
 *    is the same instinct as hidi2c's reset-on-teardown.
 * 5. Eight power switches (SystemWakeEnabled, DeviceIdleEnabled, DeviceIdleIgnoreWakeEnable, UserSetDeviceIdleEnabled,
 *    DefaultIdleState, DefaultIdleTimeout, DevicePowerUpOnS0Entry and the two port controls) are the most power
 *    configuration surface on any single driver here. The reason is that WinUSB serves UNKNOWN devices with contradictory
 *    requirements: a USB relay must stay powered or it actuates wrongly, while a USB thermometer can sleep freely. So
 *    nothing can be assumed - and DeviceIdleIgnoreWakeEnable in particular says "do not trust this device's claim that it
 *    can wake", which is the recurring theme that a device's self-description is not evidence.
 * 6. IoIncrementKeepAliveCount keeps the system awake while transfers are outstanding, because sleeping mid-transfer
 *    leaves a device in an unknown state. IoGetActivityIdIrp ties one I/O's full path - application, WinUSB, USBD,
 *    controller - into a single ETW activity id, so latency is measurable end to end. Observability built in.
 * 7. The judgement worth recording: WinUSB relieves the driver ecosystem without replacing it. Simple custom devices and
 *    standard classes need no driver; anything requiring kernel integration (network, storage) still does, and high
 *    throughput still pays WinUSB's overhead. It is a pressure valve, not a universal answer.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The complete WinUSB IOCTL surface.
 *  - Pipe management.
 *  - Isochronous transfer implementation.
 *  - The full power policy semantics.
 *  - Compatible id matching rules.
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

#define WU_POOL_TAG 0x73757577u   /* 'wuus' */
#define WU_MAX_INTERFACES 4
#define WU_MAX_PIPES 8

/* Observed strings: the power policy surface, which is the largest of any single driver here. */
static const WCHAR g_ValueInterfaceGUIDs[] = L"DeviceInterfaceGUIDs";
static const WCHAR g_ValueInterfaceGUID[] = L"DeviceInterfaceGUID";
static const WCHAR g_ValueResetPort[] = L"ResetPortEnabled";
static const WCHAR g_ValueCyclePort[] = L"CyclePortEnabled";
static const WCHAR g_ValueIsochUsed[] = L"WinusbIsochUsed";
static const WCHAR g_ValueSystemWake[] = L"SystemWakeEnabled";
static const WCHAR g_ValueDeviceIdle[] = L"DeviceIdleEnabled";
static const WCHAR g_ValueIgnoreWake[] = L"DeviceIdleIgnoreWakeEnable";
static const WCHAR g_ValueUserIdle[] = L"UserSetDeviceIdleEnabled";
static const WCHAR g_ValueDefaultIdleState[] = L"DefaultIdleState";
static const WCHAR g_ValueDefaultIdleTimeout[] = L"DefaultIdleTimeout";
static const WCHAR g_ValuePowerUpOnS0[] = L"DevicePowerUpOnS0Entry";

/* A pipe on the device, as the application sees it through WinUSB. */
typedef struct _WU_PIPE {
    UCHAR   EndpointAddress;
    UCHAR   Type;                   /* control, bulk, interrupt, isochronous */
    USHORT  MaxPacket;
    ULONG64 BytesTransferred;
    BOOLEAN Open;
} WU_PIPE, *PWU_PIPE;

/* One interface of a possibly composite device. */
typedef struct _WU_INTERFACE {
    ULONG       InterfaceIndex;
    ULONG       InterfaceNumber;
    WU_PIPE     Pipes[WU_MAX_PIPES];
    ULONG       PipeCount;
    ULONG       ResetRequests;
    ULONG       CycleRequests;
    BOOLEAN     Open;
} WU_INTERFACE, *PWU_INTERFACE;

typedef struct _WU_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WU_INTERFACE    Interfaces[WU_MAX_INTERFACES];
    ULONG           InterfaceCount;
    ULONG           KeepAliveCount;     /* non-zero blocks system sleep */
    ULONG           ActivityIds;        /* ETW correlation for end-to-end latency */
    ULONG           IdleTimeoutMs;
    ULONG           IdleMs;
    /* The eight power switches, each because some device contradicted the default. */
    BOOLEAN         SystemWakeEnabled;
    BOOLEAN         DeviceIdleEnabled;
    BOOLEAN         IgnoreWakeEnable;
    BOOLEAN         UserSetDeviceIdle;
    BOOLEAN         ResetPortEnabled;
    BOOLEAN         CyclePortEnabled;
    BOOLEAN         IsochUsed;
    BOOLEAN         PowerUpOnS0Entry;
    EX_RUNDOWN_REF  Rundown;
} WU_STATE, *PWU_STATE;

static WU_STATE g_Wu;

/* ------------------------------------------------------------------ */
/* Interfaces and pipes                                              */
/* ------------------------------------------------------------------ */

/*
 * A device is found by interface guid, not by name, because USB has no file name to open. The plural guid list is what makes
 * composite devices addressable per interface.
 * GAP: the compatible id match and the interface enumeration.
 */
static NTSTATUS
WuAddInterface(_Inout_ PWU_STATE State, _In_ ULONG InterfaceNumber, _Out_ PULONG InterfaceIndex)
{
    KIRQL irql;
    PWU_INTERFACE iface;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->InterfaceCount >= WU_MAX_INTERFACES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    iface = &State->Interfaces[State->InterfaceCount++];
    RtlZeroMemory(iface, sizeof(*iface));
    iface->InterfaceIndex = State->InterfaceCount;
    iface->InterfaceNumber = InterfaceNumber;
    iface->Open = TRUE;
    if (State->InterfaceCount > 1) {
        (VOID)g_ValueInterfaceGUIDs;    /* more than one: the plural form applies */
    } else {
        (VOID)g_ValueInterfaceGUID;     /* the original single-guid form */
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *InterfaceIndex = iface->InterfaceIndex;
    return STATUS_SUCCESS;
}

static NTSTATUS
WuAddPipe(_Inout_ PWU_STATE State, _In_ ULONG InterfaceIndex, _In_ UCHAR EndpointAddress,
          _In_ UCHAR Type, _In_ USHORT MaxPacket)
{
    ULONG i;

    if ((EndpointAddress & 0x7F) == 0 || Type > 3) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->InterfaceCount; i++) {
        PWU_INTERFACE iface = &State->Interfaces[i];

        if (iface->InterfaceIndex != InterfaceIndex) {
            continue;
        }
        if (iface->PipeCount >= WU_MAX_PIPES) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        iface->Pipes[iface->PipeCount].EndpointAddress = EndpointAddress;
        iface->Pipes[iface->PipeCount].Type = Type;
        iface->Pipes[iface->PipeCount].MaxPacket = MaxPacket;
        iface->Pipes[iface->PipeCount].Open = TRUE;
        iface->PipeCount++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Transfers                                                         */
/* ------------------------------------------------------------------ */

/*
 * A transfer in flight must block system sleep: sleeping mid-transfer leaves the device in an unknown state, and on resume
 * nobody knows what completed. That is what keep-alive is for.
 * GAP: the URB submission through USBD.
 */
static NTSTATUS
WuTransfer(_Inout_ PWU_STATE State, _In_ ULONG InterfaceIndex, _In_ UCHAR EndpointAddress,
           _In_ ULONG Length)
{
    ULONG i;
    ULONG j;

    for (i = 0; i < State->InterfaceCount; i++) {
        PWU_INTERFACE iface = &State->Interfaces[i];

        if (iface->InterfaceIndex != InterfaceIndex || !iface->Open) {
            continue;
        }
        for (j = 0; j < iface->PipeCount; j++) {
            if (iface->Pipes[j].EndpointAddress != EndpointAddress) {
                continue;
            }
            State->KeepAliveCount++;
            State->ActivityIds++;           /* one ETW activity id per transfer */
            iface->Pipes[j].BytesTransferred += Length;
            State->KeepAliveCount--;        /* released on completion */
            State->IdleMs = 0;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Recovery                                                          */
/* ------------------------------------------------------------------ */

/*
 * A bricked device answers nothing, and the only way back is to reset the port or cut its power. Both are opt-in because
 * they interrupt every other user of the port, and a composite device may lose unrelated interfaces.
 */
static NTSTATUS
WuResetPort(_Inout_ PWU_STATE State, _In_ ULONG InterfaceIndex, _In_ BOOLEAN CyclePower)
{
    ULONG i;

    for (i = 0; i < State->InterfaceCount; i++) {
        PWU_INTERFACE iface = &State->Interfaces[i];

        if (iface->InterfaceIndex != InterfaceIndex) {
            continue;
        }
        if (CyclePower) {
            if (!State->CyclePortEnabled) {
                return STATUS_UNSUCCESSFUL;     /* policy off: a power cycle would disturb the port */
            }
            iface->CycleRequests++;
            (VOID)g_ValueCyclePort;
        } else {
            if (!State->ResetPortEnabled) {
                return STATUS_UNSUCCESSFUL;
            }
            iface->ResetRequests++;
            (VOID)g_ValueResetPort;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Power policy                                                      */
/* ------------------------------------------------------------------ */

/*
 * Eight switches because WinUSB serves unknown devices with contradictory requirements: a relay must not lose power, a
 * thermometer may sleep at will. IgnoreWakeEnable exists for devices that claim they can wake the system and then fail to,
 * which is the recurring lesson that a device's self-description is not evidence.
 */
static VOID
WuLoadPowerPolicy(_Inout_ PWU_STATE State)
{
    State->SystemWakeEnabled = FALSE;
    State->DeviceIdleEnabled = TRUE;
    State->IgnoreWakeEnable = FALSE;
    State->UserSetDeviceIdle = FALSE;
    State->ResetPortEnabled = TRUE;
    State->CyclePortEnabled = FALSE;
    State->IsochUsed = FALSE;
    State->PowerUpOnS0Entry = FALSE;
    State->IdleTimeoutMs = 5000;

    (VOID)g_ValueSystemWake;
    (VOID)g_ValueDeviceIdle;
    (VOID)g_ValueIgnoreWake;
    (VOID)g_ValueUserIdle;
    (VOID)g_ValueDefaultIdleState;
    (VOID)g_ValueDefaultIdleTimeout;
    (VOID)g_ValuePowerUpOnS0;
    (VOID)g_ValueIsochUsed;
}

static VOID
WuTick(_Inout_ PWU_STATE State, _In_ ULONG ElapsedMs)
{
    if (State->KeepAliveCount != 0 || !State->DeviceIdleEnabled) {
        State->IdleMs = 0;                  /* activity, or idling is disabled */
        return;
    }
    State->IdleMs += ElapsedMs;
    if (State->IdleTimeoutMs != 0 && State->IdleMs >= State->IdleTimeoutMs) {
        State->IdleMs = 0;
        /* GAP: the idle IRP that suspends the device. */
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WuPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG interfaceIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wu, sizeof(g_Wu));
    KeInitializeSpinLock(&g_Wu.Lock);
    ExInitializeRundownProtection(&g_Wu.Rundown);
    WuLoadPowerPolicy(&g_Wu);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wu.Self = deviceObject;

    /* A vendor-specific device with a bulk pair and an interrupt pipe, then one transfer. */
    (VOID)WuAddInterface(&g_Wu, 0, &interfaceIndex);
    (VOID)WuAddPipe(&g_Wu, interfaceIndex, 0x01, 2, 512);   /* bulk OUT */
    (VOID)WuAddPipe(&g_Wu, interfaceIndex, 0x82, 2, 512);   /* bulk IN */
    (VOID)WuAddPipe(&g_Wu, interfaceIndex, 0x83, 3, 8);     /* interrupt IN */
    (VOID)WuTransfer(&g_Wu, interfaceIndex, 0x82, 4096);
    (VOID)WuResetPort(&g_Wu, interfaceIndex, FALSE);
    WuTick(&g_Wu, 6000);

    /* The KMDF registration, the USBD interface and the WinUSB IOCTLs are GAPs: wdf.h, usbdlib.h and winusbio.h are not in
     * this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WuPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WuPassThrough;
    return STATUS_SUCCESS;
}
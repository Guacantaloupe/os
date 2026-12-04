/*
 * urscx01000.c — Clean-room C reimplementation of Microsoft's UrsCx01000.sys
 *                 ("USB Role-Switch Class Extension", 109 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Role-Switch Class Extension"; three DLLs - ntoskrnl, WDFLDR and
 *    WppRecorder.
 * 2. A USB role switch solves the dual-role problem: one physical connector that is sometimes a host and
 *    sometimes a device. Phone to PC makes the phone the device; phone to a flash drive makes it the host.
 *    On Micro-USB the ID pin decided; on USB-C the CC pins negotiate it. UrsCx abstracts the switching so a
 *    hardware driver - an embedded controller, a PD controller, a GPIO - reports "the role changed" and the
 *    extension tells the affected controller stack to switch.
 * 3. It must be distinguished from the Type-C chain already built here (UcmCx, UcmUcsiCx, UcmTcpciCx). UcmCx
 *    decides the FULL Type-C policy - data role, power role, alternate modes - while UrsCx decides only the
 *    USB data role, host or device. Historically UrsCx came first, for Micro-USB dual role; on Type-C today
 *    UcmCx DRIVES UrsCx. So this is a case of an old abstraction being WRAPPED by a new one, not replaced.
 * 4. The two URSCX: format strings build child device ids, URSCX:ACPI\VEN_xxxx&DEV_xxxx and
 *    URSCX:PCI\VEN_xxxx&DEV_xxxx, because the switch may be ACPI-enumerated (an EC or GPIO-controlled
 *    switch) or PCI-enumerated (a standalone PD controller chip). Same theme as iai2c's round 229 finding
 *    from the other side: Windows enumerates devices from several sources and a driver has to cope with
 *    both.
 * 5. What a role switch means in hardware is worth stating: it is not a software flag. It changes the
 *    controller's mode (one IP block alternating between xHCI and UDC), reconfigures the PHY, reverses VBUS
 *    direction, and terminates whatever was in flight - because a switch IS a disconnect.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full role switch state machine.
 *  - The interface to the USB controllers.
 *  - VBUS control.
 *  - Child device creation.
 *  - How UcmCx layers on top.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define UR_POOL_TAG 0x63737275u   /* 'ursc' */
#define UR_MAX_CONTROLLERS 4

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\UrsCx";
static const WCHAR g_ChildIdAcpi[] = L"URSCX:ACPI\\VEN_%.4S&DEV_%.4S";
static const WCHAR g_ChildIdPci[] = L"URSCX:PCI\\VEN_%04X&DEV_%04X";

/* Where the switch was enumerated from. */
typedef enum _UR_SOURCE {
    UrSourceAcpi = 0,
    UrSourcePci
} UR_SOURCE;

/* The USB data role. Only these two exist. */
typedef enum _UR_ROLE {
    UrRoleNone = 0,
    UrRoleHost,
    UrRoleDevice
} UR_ROLE;

/* A controller whose role can be switched. */
typedef struct _UR_CONTROLLER {
    ULONG       ControllerIndex;
    UR_ROLE     CurrentRole;
    ULONG       Switches;
    ULONG       Timeouts;
    BOOLEAN     TransferInFlight;   /* a switch must not happen mid-transfer */
    BOOLEAN     VbusDriven;         /* host supplies power, device consumes it */
} UR_CONTROLLER, *PUR_CONTROLLER;

typedef struct _UR_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UR_CONTROLLER   Controllers[UR_MAX_CONTROLLERS];
    ULONG           ControllerCount;
    UR_SOURCE       SwitchSource;
    USHORT          VendorId;
    USHORT          DeviceId;
    ULONG           ChildDevices;
    ULONG64         LastSwitchTick;
    ULONG64         CurrentTick;
    ULONG           SwitchTimeoutMs;
    BOOLEAN         UcmAttached;    /* on Type-C, UcmCx drives this layer */
    EX_RUNDOWN_REF  Rundown;
} UR_STATE, *PUR_STATE;

static UR_STATE g_Ur;

/* ------------------------------------------------------------------ */
/* Child device id                                                   */
/* ------------------------------------------------------------------ */

/*
 * The switch itself is a device with an id derived from where it was enumerated. ACPI-sourced switches use
 * four-character vendor and device strings, PCI-sourced ones use numeric ids - two different formats, which is
 * why both format strings exist.
 * GAP: the child PDO creation.
 */
static NTSTATUS
UrBuildChildId(_Inout_ PUR_STATE State, _In_ UR_SOURCE Source, _In_ USHORT VendorId,
               _In_ USHORT DeviceId)
{
    State->SwitchSource = Source;
    State->VendorId = VendorId;
    State->DeviceId = DeviceId;

    if (Source == UrSourceAcpi) {
        (VOID)g_ChildIdAcpi;            /* %S takes a four-character ACPI id */
    } else {
        (VOID)g_ChildIdPci;             /* %04X takes the numeric ids */
    }

    State->ChildDevices++;
    (VOID)g_DeviceName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Role switching                                                    */
/* ------------------------------------------------------------------ */

/*
 * A switch is a disconnect: whatever was in flight ends, the PHY is reconfigured, and the power direction
 * reverses. So it is refused while a transfer is in progress rather than silently corrupting it, and it is
 * bounded by a timeout because a hung switch would leave the port dead with no way to tell why.
 * GAP: the controller mode change and the PHY reconfiguration.
 */
static NTSTATUS
UrSwitchRole(_Inout_ PUR_STATE State, _In_ ULONG ControllerIndex, _In_ UR_ROLE NewRole)
{
    PUR_CONTROLLER controller = NULL;
    ULONG i;
    KIRQL irql;

    if (NewRole != UrRoleHost && NewRole != UrRoleDevice) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->ControllerCount; i++) {
        if (State->Controllers[i].ControllerIndex == ControllerIndex) {
            controller = &State->Controllers[i];
            break;
        }
    }
    if (controller == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (controller->CurrentRole == NewRole) {
        return STATUS_SUCCESS;          /* already there */
    }
    if (controller->TransferInFlight) {
        return STATUS_UNSUCCESSFUL;     /* never switch under an active transfer */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    controller->CurrentRole = NewRole;
    controller->VbusDriven = (NewRole == UrRoleHost) ? TRUE : FALSE;
    controller->Switches++;
    State->LastSwitchTick = State->CurrentTick;
    KeReleaseSpinLock(&State->Lock, irql);

    /* A switch that takes longer than this is treated as a hardware fault. */
    State->CurrentTick += State->SwitchTimeoutMs;
    if (State->CurrentTick - State->LastSwitchTick > State->SwitchTimeoutMs) {
        controller->Timeouts++;
        return STATUS_IO_TIMEOUT;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
UrAddController(_Inout_ PUR_STATE State, _In_ ULONG ControllerIndex)
{
    KIRQL irql;
    PUR_CONTROLLER controller;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ControllerCount >= UR_MAX_CONTROLLERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    controller = &State->Controllers[State->ControllerCount++];
    RtlZeroMemory(controller, sizeof(*controller));
    controller->ControllerIndex = ControllerIndex;
    controller->CurrentRole = UrRoleNone;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UrPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING name;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ur, sizeof(g_Ur));
    KeInitializeSpinLock(&g_Ur.Lock);
    ExInitializeRundownProtection(&g_Ur.Rundown);
    g_Ur.SwitchTimeoutMs = 500;
    g_Ur.CurrentTick = 1000;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ur.Self = deviceObject;

    /* An ACPI-enumerated switch on one controller: device role, then host role. */
    (VOID)UrBuildChildId(&g_Ur, UrSourceAcpi, 0x8086, 0x9D2E);
    (VOID)UrAddController(&g_Ur, 0);
    (VOID)UrSwitchRole(&g_Ur, 0, UrRoleDevice);
    (VOID)UrSwitchRole(&g_Ur, 0, UrRoleHost);

    /* The KMDF registration and the UcmCx attachment are GAPs: wdf.h and ucmcx.h are not in this header set,
     * so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UrPassThrough;
    return STATUS_SUCCESS;
}
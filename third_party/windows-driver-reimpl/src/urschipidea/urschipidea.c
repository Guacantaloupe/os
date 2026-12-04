/*
 * urschipidea.c — Clean-room C reimplementation of Microsoft's urschipidea.sys
 *                 ("USB Role-Switch Driver for Chipidea Core")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Role-Switch Driver for Chipidea Core"; the
 *    image links WDFLDR.SYS (KMDF) and WppRecorder.sys (WPP).
 * 2. Mechanism, and the key finding - compare with the sibling
 *    src/urssynopsys/urssynopsys.c:
 *
 *      urssynopsys                    this driver
 *      MmMapIoSpaceEx  (maps MMIO)    no MmMapIoSpace at all
 *      IoConnectInterruptEx (ISR)     no interrupt import at all
 *      WDM, drives the hardware       KMDF + WPP, delegates the register work
 *
 *    So under one URS framework there are two different shapes: the Synopsys
 *    variant controls the hardware directly, the ChipIdea variant delegates the
 *    register access and only owns the role semantics plus tracing. The two
 *    import sets barely intersect, which is a shape-level difference - it
 *    cannot be inferred by renaming one into the other.
 *
 *    WppAutoLogStart / Stop / Trace plus WppRecorderReplay are the WPP
 *    in-memory flight recorder: the last records can be replayed later, which is
 *    how a role-switch problem gets diagnosed after the fact.
 *
 * Documented gaps (marked inline):
 *  - Who actually performs the register access (class extension or parent bus).
 *  - What triggers a role switch (ACPI _DSM, GPIO or a WMI request).
 *  - The WPP control GUID and log levels.
 *  - What MmGetSystemRoutineAddress resolves.
 *  - The URS framework connection interface.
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

/* WDF and WPP are not available in this header set: keep them opaque and mark
 * the binding as a gap rather than inventing layouts. */
typedef PVOID UC_WDFDEVICE;
typedef PVOID UC_WDFDRIVER;
typedef PVOID UC_WDFQUEUE;

/* WppRecorder.sys (declared locally; no wpprecorder.h in the DDK set). */
NTKERNELAPI NTSTATUS NTAPI WppAutoLogStart(_In_ PVOID Control, _In_ PVOID Device,
                                            _In_ PVOID RegistryPath, _Out_ PVOID *Handle);
NTKERNELAPI VOID NTAPI WppAutoLogStop(_In_ PVOID Handle);
NTKERNELAPI NTSTATUS NTAPI WppAutoLogTrace(_In_ PVOID Handle, _In_ ULONG Level,
                                            _In_ ULONG Flags, _In_ PVOID Message);

#define UC_POOL_TAG 0x63437255u   /* 'URcC' */

typedef enum _UC_ROLE {
    UcRoleNone = 0,
    UcRoleHost,
    UcRoleDevice
} UC_ROLE;

typedef struct _UC_CONTEXT {
    UC_WDFDEVICE        Device;
    PVOID               WppHandle;          /* WPP flight recorder */
    ULONG               RequestedRole;
    ULONG               CurrentRole;
    KSPIN_LOCK          RoleLock;
    UNICODE_STRING      InterfaceName;
} UC_CONTEXT, *PUC_CONTEXT;

static UC_CONTEXT g_Uc;

/* ------------------------------------------------------------------ */
/* WPP tracing lifecycle                                              */
/* ------------------------------------------------------------------ */

static NTSTATUS
UcStartTracing(_Inout_ PUC_CONTEXT Context, _In_ PCWSTR RegistryPath)
{
    UNICODE_STRING path;
    NTSTATUS status;

    RtlInitUnicodeString(&path, (PWSTR)RegistryPath);
    status = WppAutoLogStart(NULL, Context->Device, &path, &Context->WppHandle);
    if (!NT_SUCCESS(status)) {
        Context->WppHandle = NULL;
    }
    return status;
}

static VOID
UcStopTracing(_Inout_ PUC_CONTEXT Context)
{
    if (Context->WppHandle != NULL) {
        WppAutoLogStop(Context->WppHandle);
        Context->WppHandle = NULL;
    }
}

/* ------------------------------------------------------------------ */
/* Role state machine (semantics only - the registers are delegated)  */
/* ------------------------------------------------------------------ */

/*
 * The ChipIdea variant owns the role decision but not the register write: no
 * MmMapIoSpace and no interrupt import exist in this image, so the hardware
 * action is delegated to the class extension or the parent bus.
 * GAP: the delegation target.
 */
static NTSTATUS
UcRequestRole(_Inout_ PUC_CONTEXT Context, _In_ UC_ROLE Role)
{
    KIRQL irql;

    if (Role != UcRoleHost && Role != UcRoleDevice) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&Context->RoleLock, &irql);
    Context->RequestedRole = (ULONG)Role;
    KeReleaseSpinLock(&Context->RoleLock, irql);

    if (Context->WppHandle != NULL) {
        /* The trace record is the driver's own observable behaviour. */
        (VOID)WppAutoLogTrace(Context->WppHandle, 1, 0, (PVOID)&Role);
    }

    /* GAP: hand the request to the component that performs the register write,
     * then wait for the hardware status before committing CurrentRole. */
    KeAcquireSpinLock(&Context->RoleLock, &irql);
    Context->CurrentRole = Context->RequestedRole;
    KeReleaseSpinLock(&Context->RoleLock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                   */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UcDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING routine;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uc, sizeof(g_Uc));
    RtlInitUnicodeString(&g_Uc.InterfaceName, L"\\Device\\UrsChipidea");
    KeInitializeSpinLock(&g_Uc.RoleLock);

    status = IoCreateDevice(DriverObject, 0, &g_Uc.InterfaceName,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Uc.Device = (UC_WDFDEVICE)deviceObject;

    (VOID)UcStartTracing(&g_Uc, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\urschipidea");
    (VOID)UcRequestRole(&g_Uc, UcRoleDevice);

    /* MmGetSystemRoutineAddress resolves a version-dependent entry point.
     * GAP: which one. */
    RtlInitUnicodeString(&routine, L"UrsIoConnect");
    (VOID)MmGetSystemRoutineAddress(&routine);

    /* WMI exposes the current role to management. */
    (VOID)IoWMIRegistrationControl(deviceObject, WMIREG_ACTION_REGISTER);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UcDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UcDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = UcDispatch;

    (VOID)&UcStopTracing;
    return STATUS_SUCCESS;
}
/*
 * vmgid.c — Clean-room C reimplementation of Microsoft's vmgid.sys
 *            ("Virtual Machine Guest Infrastructure Driver" 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Virtual Machine Guest Infrastructure Driver"; no
 *    service group, demand start. .text is 3447 bytes - the smallest code section
 *    in this project. Nine imports in total across three DLLs.
 * 2. The complete import list:
 *      ntoskrnl (3)  DbgPrintEx, __C_specific_handler, RtlCopyUnicodeString
 *      winhv    (1)  WinHvQueryReferenceCounter
 *      WDFLDR   (5)  WdfVersionBind, WdfVersionBindClass, WdfVersionUnbind,
 *                    WdfVersionUnbindClass, WdfLdrQueryInterface
 *    The only substantive kernel call is WinHvQueryReferenceCounter: it asks the
 *    hypervisor for a reference count. Everything else is KMDF binding, a debug
 *    print, exception handling and a string copy. A driver this thin does exactly
 *    one thing.
 * 3. The SDDL is where the information is:
 *      D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGWGX;;;LS)
 *    SYSTEM gets full control, but Administrators and LOCAL SERVICE get only
 *    read/write/execute - no delete, no change-permissions. LocalService is the
 *    interesting entry: the Hyper-V integration services run as LocalService, so
 *    the device has to be reachable by them, and the ACL is deliberately narrow.
 * 4. So: create \Device\VmGid, lock it down to those three principals, query the
 *    hypervisor reference counter, and hand it up through KMDF.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - What object WinHvQueryReferenceCounter counts references for.
 *  - The exact user-mode surface (KMDF queue or IOCTL).
 *  - What the count is used for (unload protection? a reference lease?).
 *  - How the KMDF objects map onto the device name.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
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
NTKERNELAPI NTSTATUS NTAPI WinHvQueryReferenceCounter(_Out_ PULONG64 Counter);

#define VG_POOL_TAG 0x64696776u   /* 'vgid' */

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\VmGid";
static const WCHAR g_DosName[] = L"\\DosDevices\\VmGid";
static const WCHAR g_Sddl[] =
    L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGWGX;;;LS)";

/*
 * The three principals the ACL names. LS (LocalService) is the one that matters:
 * the Hyper-V integration services run under it.
 */
typedef enum _VG_PRINCIPAL {
    VgPrincipalSystem = 0,          /* SY - full control */
    VgPrincipalAdministrators,      /* BA - read/write/execute */
    VgPrincipalLocalService         /* LS - read/write/execute */
} VG_PRINCIPAL;

typedef struct _VG_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ULONG64         LastCounter;    /* WinHvQueryReferenceCounter result */
    UNICODE_STRING  Sddl;
    BOOLEAN         CounterAvailable;
    EX_RUNDOWN_REF  Rundown;
} VG_STATE, *PVG_STATE;

static VG_STATE g_Vg;

/* ------------------------------------------------------------------ */
/* Reference counter                                                 */
/* ------------------------------------------------------------------ */

/*
 * The one substantive call in the driver: ask the hypervisor how many references
 * exist. If the hypervisor is not present the count is simply unavailable - this
 * is not an error worth failing the device over.
 * GAP: which object this counts, and what the consumer does with the number.
 */
static NTSTATUS
VgQueryCounter(_Inout_ PVG_STATE State)
{
    ULONG64 counter = 0;
    KIRQL irql;
    NTSTATUS status;

    status = WinHvQueryReferenceCounter(&counter);
    if (!NT_SUCCESS(status)) {
        State->CounterAvailable = FALSE;
        return status;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    State->LastCounter = counter;
    State->CounterAvailable = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Security                                                          */
/* ------------------------------------------------------------------ */

/*
 * The descriptor allows SYSTEM full control and BA/LS read-write-execute only.
 * Note what is NOT granted: no DELETE, no WRITE_DAC, no WRITE_OWNER for the
 * non-SYSTEM principals. That narrowness is deliberate - a service must be able
 * to USE the device but not change who else can.
 * GAP: building the descriptor needs ACL types this header set does not expose,
 * so the SDDL text is what is recorded here.
 */
static const WCHAR *
VgGetSddl(_In_ PVG_STATE State)
{
    UNREFERENCED_PARAMETER(State);
    return g_Sddl;
}

static BOOLEAN
VgPrincipalMayConfigure(_In_ VG_PRINCIPAL Principal)
{
    return (Principal == VgPrincipalSystem) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VgDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVG_STATE state = (PVG_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;
    ULONG64 counter = 0;

    UNREFERENCED_PARAMETER(stack);

    /* Refreshing on demand is what the reference count is for. */
    status = VgQueryCounter(state);
    if (NT_SUCCESS(status)) {
        counter = state->LastCounter;
    }

    /* GAP: the IOCTL codes and the output structure. Only the counter is
     * reflected into the information field so the path is visible. */
    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = (ULONG_PTR)counter;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
VgPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING dos;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vg, sizeof(g_Vg));
    KeInitializeSpinLock(&g_Vg.Lock);
    ExInitializeRundownProtection(&g_Vg.Rundown);
    RtlInitUnicodeString(&g_Vg.Sddl, (PWSTR)g_Sddl);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, sizeof(VG_STATE), &name,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vg.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Vg;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    /* The counter being unavailable is not a reason to fail the device: the
     * hypervisor may simply not be present. */
    (VOID)VgQueryCounter(&g_Vg);

    /* KMDF registration is a GAP: wdf.h is not in this header set, so
     * WdfDriverCreate / WdfDeviceCreate are recorded rather than approximated.
     * The ACL and counter logic above is the verifiable part. */
    (VOID)VgGetSddl;
    (VOID)&VgPrincipalMayConfigure;
    (VOID)RtlCopyUnicodeString;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VgPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VgPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = VgDeviceControl;
    return STATUS_SUCCESS;
}
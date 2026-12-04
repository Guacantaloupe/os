/*
 * acpiex.c — Clean-room C reimplementation of Microsoft's acpiex.sys
 *             ("ACPIEx Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "ACPIEx Driver"; three DLLs - ntoskrnl, WppRecorder
 *    and WDFLDR (so it is KMDF).
 * 2. Its relationship to acpi.sys (done as round 112) is visible from the imports
 *    alone: acpi.sys imports 12 HAL functions including HalGetMessageRoutingInfo
 *    and HalConvertDeviceIdtToIrql - the ones that really touch interrupt routing.
 *    acpiex imports NO HAL at all. So acpiex is the layer ABOVE: it turns the ACPI
 *    namespace into a PnP device tree and owns the resource hub, while the AML
 *    interpreter stays in acpi.sys. The import set settles the layering.
 * 3. The strings:
 *      \Device\RESOURCE_HUB and \DosDevices\RESOURCE_HUB - the SAME device name
 *          acpi.sys carries, which is worth noting as a name shared across two
 *          drivers.
 *      the SDDL is the interesting one:
 *          D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)
 *          UD is USER MODE DRIVERS (S-1-5-84-...), the UMDF host identity. Very few
 *          kernel devices grant UD; here it means user-mode drivers may obtain ACPI
 *          resources - which is how a GPIO or I2C controller gets handed to a UMDF
 *          driver. Compare the other SDDLs in this project: most grant only
 *          SY/BA, some LS/NS, and only this one grants UD.
 *      RS:DEFAULT is the default resource-set descriptor prefix, and the two
 *          format strings (%s\%s\%s and %s%08x%08x) build instance paths.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Which instance-path format is used where.
 *  - The resource hub IOCTL set.
 *  - Exactly which resource types this opens to user-mode drivers.
 *  - How two drivers coexist with the same device name.
 *  - The default resource set behind RS:DEFAULT.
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

#define AX_POOL_TAG 0x78657061u   /* 'apex' */
#define AX_MAX_INSTANCES 32

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\RESOURCE_HUB";
static const WCHAR g_DosName[] = L"\\DosDevices\\RESOURCE_HUB";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)";
static const WCHAR g_ResourceSetDefault[] = L"RS:DEFAULT";
static const WCHAR g_PathFormatThree[] = L"%s\\%s\\%s";
static const WCHAR g_PathFormatNumeric[] = L"%s%08x%08x";

/* Which principal an ACL entry names. UD only appears in this driver. */
typedef enum _AX_PRINCIPAL {
    AxSystem = 0,               /* SY */
    AxAdministrators,           /* BA */
    AxUserModeDrivers           /* UD - the UMDF host identity */
} AX_PRINCIPAL;

/* One resource allocation handed to a consumer. */
typedef struct _AX_ALLOCATION {
    ULONG       InstanceIndex;
    ULONG64     PhysicalAddress;
    ULONG64     Length;
    AX_PRINCIPAL Consumer;      /* who asked: kernel, admin service or UMDF */
    BOOLEAN     Granted;
} AX_ALLOCATION, *PAX_ALLOCATION;

typedef struct _AX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UNICODE_STRING  Sddl;
    UNICODE_STRING  ResourceSetDefault;
    AX_ALLOCATION   Allocations[AX_MAX_INSTANCES];
    ULONG           AllocationCount;
    ULONG           UmdfGrantCount;     /* how often UD was served */
    EX_RUNDOWN_REF  Rundown;
} AX_STATE, *PAX_STATE;

static AX_STATE g_Ax;

/* ------------------------------------------------------------------ */
/* Instance path                                                     */
/* ------------------------------------------------------------------ */

/*
 * Two formats exist. The three-part one composes hierarchy; the numeric one
 * composes a flat identity from two 32-bit values (a device number and a function,
 * or two halves of an ACPI id).
 * GAP: which format applies to which node kind.
 */
static ULONG
AxBuildInstancePath(_In_ BOOLEAN Hierarchical, _In_ PCWSTR A, _In_ ULONG Low,
                    _In_ ULONG High, _Out_writes_(Capacity) PWSTR Buffer, _In_ ULONG Capacity)
{
    ULONG written = 0;
    ULONG i;
    static const WCHAR hex[] = L"0123456789abcdef";

    if (Buffer == NULL || Capacity < 32) {
        return 0;
    }

    if (Hierarchical) {
        /* GAP: the real formatting; only the shape is reproduced. */
        for (i = 0; A[i] != L'\0' && written + 2 < Capacity; i++) {
            Buffer[written++] = A[i];
        }
        Buffer[written++] = L'\\';
    } else {
        for (i = 0; A[i] != L'\0' && written + 10 < Capacity; i++) {
            Buffer[written++] = A[i];
        }
        for (i = 0; i < 8; i++) {
            Buffer[written++] = hex[(High >> ((7 - i) * 4)) & 0xF];
        }
        for (i = 0; i < 8; i++) {
            Buffer[written++] = hex[(Low >> ((7 - i) * 4)) & 0xF];
        }
    }
    Buffer[written] = L'\0';

    (VOID)g_PathFormatThree;
    (VOID)g_PathFormatNumeric;
    return written;
}

/* ------------------------------------------------------------------ */
/* Resource hub                                                      */
/* ------------------------------------------------------------------ */

/*
 * The ACL is what matters here: SY and BA get full control as usual, but this is
 * the only driver in the project that also grants UD - user-mode drivers. That is
 * how a UMDF driver obtains an ACPI resource such as a GPIO or I2C controller.
 * GAP: which resource types are opened to UD.
 */
static BOOLEAN
AxMayRequest(_In_ PAX_STATE State, _In_ AX_PRINCIPAL Principal)
{
    switch (Principal) {
    case AxSystem:
    case AxAdministrators:
        return TRUE;
    case AxUserModeDrivers:
        State->UmdfGrantCount++;
        (VOID)g_Sddl;
        return TRUE;                /* the UD ace is present */
    default:
        return FALSE;
    }
}

static NTSTATUS
AxAllocate(_Inout_ PAX_STATE State, _In_ ULONG64 Address, _In_ ULONG64 Length,
           _In_ AX_PRINCIPAL Principal, _Out_ PAX_ALLOCATION *Granted)
{
    KIRQL irql;
    PAX_ALLOCATION allocation;

    if (!AxMayRequest(State, Principal)) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->AllocationCount >= AX_MAX_INSTANCES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    allocation = &State->Allocations[State->AllocationCount++];
    RtlZeroMemory(allocation, sizeof(*allocation));
    allocation->InstanceIndex = State->AllocationCount;
    allocation->PhysicalAddress = Address;
    allocation->Length = Length;
    allocation->Consumer = Principal;
    allocation->Granted = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ResourceSetDefault;
    *Granted = allocation;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AxDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the resource hub IOCTL set. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
AxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    PAX_ALLOCATION allocation = NULL;
    WCHAR pathBuffer[64];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ax, sizeof(g_Ax));
    KeInitializeSpinLock(&g_Ax.Lock);
    ExInitializeRundownProtection(&g_Ax.Rundown);
    RtlInitUnicodeString(&g_Ax.Sddl, (PWSTR)g_Sddl);
    RtlInitUnicodeString(&g_Ax.ResourceSetDefault, (PWSTR)g_ResourceSetDefault);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, sizeof(AX_STATE), &name,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ax.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Ax;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    RtlZeroMemory(pathBuffer, sizeof(pathBuffer));
    (VOID)AxBuildInstancePath(FALSE, L"ACPI", 0x1234, 0x0000, pathBuffer, 64);
    (VOID)AxAllocate(&g_Ax, 0xFED00000, 0x1000, AxUserModeDrivers, &allocation);

    /* KMDF registration is a GAP: wdf.h is not in this header set, so
     * WdfDriverCreate / WdfDeviceCreate are recorded, not approximated. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = AxDeviceControl;
    return STATUS_SUCCESS;
}
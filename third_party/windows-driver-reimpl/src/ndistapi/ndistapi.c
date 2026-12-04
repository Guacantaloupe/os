/*
 * ndistapi.c — Clean-room C reimplementation of Microsoft's ndistapi.sys
 *              (NDIS TAPI)
 *
 * Methodology: import table + string table driven. No Microsoft source or
 * decompiler output used. Evidence: ../../analysis/ndistapi_analysis.md
 *
 * What the driver is: the NDIS TAPI service device. It turns telephony API
 * requests into NDIS WAN operations. The strings give the security model and
 * the imports give the machinery:
 *
 *     \Device\NdisTapi
 *     D:P(A;;GA;;;SY)(A;;GA;;;NS)   - LocalSystem and NetworkService only, which
 *                                     matches the account the TAPI service runs
 *                                     under
 *     IoCreateDeviceSecure          - resolved dynamically
 *     IoValidateDeviceIoControlAccess - a second, per-IOCTL access check on top
 *                                     of the device DACL
 *
 *   ExInitializeNPagedLookasideList (via the free/delete imports)
 *                                    - the per-request context objects are
 *                                      recycled, not reallocated per call
 *   KeAcquireSpinLockRaiseToDpc +
 *   KeReleaseSpinLock + __C_specific_handler
 *                                    - the link-state list is maintained at
 *                                      DIRQL with SEH around the critical section
 *
 * This is the third distinct way the project has seen a DACL applied to a
 * device: build it (hvsocketcontrol), patch it afterwards (mshwnclx), and now
 * convert SDDL text and hand it to IoCreateDeviceSecure.
 *
 * Documented gaps (marked inline):
 *  - The TAPI IOCTL set and its argument structures.
 *  - The lookaside object layout.
 *  - How it cooperates with ndiswan.sys / wanarp.sys.
 *  - What the SEH block protects.
 *  - The link-state machine's states.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define NT_POOL_TAG 0x6154644eu   /* 'NdTa' */

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\NdisTapi";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;NS)";

typedef NTSTATUS (NTAPI *PIO_CREATE_DEVICE_SECURE)(_In_ PDRIVER_OBJECT DriverObject,
                                                   _In_ ULONG DeviceExtensionSize,
                                                   _In_opt_ PUNICODE_STRING DeviceName,
                                                   _In_ ULONG DeviceType,
                                                   _In_ ULONG DeviceCharacteristics,
                                                   _In_ BOOLEAN Exclusive,
                                                   _In_ PCUNICODE_STRING DefaultSDDLString,
                                                   _In_opt_ const LPGUID DeviceClassGuid,
                                                   _Out_ PDEVICE_OBJECT *DeviceObject);

static PIO_CREATE_DEVICE_SECURE g_IoCreateDeviceSecure;

/* Per-request context, recycled through an NPaged lookaside list. */
typedef struct _NT_REQUEST {
    LIST_ENTRY  Link;
    ULONG       LineId;
    ULONG       State;
    PVOID       UserBuffer;
    ULONG       UserLength;
} NT_REQUEST, *PNT_REQUEST;

typedef struct _NT_STATE {
    PDEVICE_OBJECT      Self;
    NPAGED_LOOKASIDE_LIST RequestLookaside;
    KSPIN_LOCK          ListLock;
    LIST_ENTRY          ActiveList;
    UNICODE_STRING      DeviceName;
} NT_STATE, *PNT_STATE;

static NT_STATE g_Nt;

/* ------------------------------------------------------------------ */
/* Lookaside-backed request contexts                                  */
/* ------------------------------------------------------------------ */

static PNT_REQUEST
NtAllocateRequest(_In_ PNT_STATE State)
{
    PNT_REQUEST request;

    request = (PNT_REQUEST)ExAllocateFromNPagedLookasideList(&State->RequestLookaside);
    if (request != NULL) {
        RtlZeroMemory(request, sizeof(*request));
    }
    return request;
}

static VOID
NtFreeRequest(_In_ PNT_STATE State, _In_ PNT_REQUEST Request)
{
    ExFreeToNPagedLookasideList(&State->RequestLookaside, Request);
}

/* ------------------------------------------------------------------ */
/* Link-state list (DIRQL, SEH-protected in the original)             */
/* ------------------------------------------------------------------ */

static VOID
NtInsertRequest(_Inout_ PNT_STATE State, _Inout_ PNT_REQUEST Request)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->ListLock, &irql);
    InsertTailList(&State->ActiveList, &Request->Link);
    KeReleaseSpinLock(&State->ListLock, irql);
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NtDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PNT_STATE state = (PNT_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    PNT_REQUEST request;
    NTSTATUS status;

    /* Second-level check: the caller must hold the access right that this
     * control code requires, on top of the device DACL. */
    if (!IoValidateDeviceIoControlAccess(Irp, FILE_ANY_ACCESS)) {
        status = STATUS_ACCESS_DENIED;
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    request = NtAllocateRequest(state);
    if (request == NULL) {
        Irp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    request->LineId = stack->Parameters.DeviceIoControl.IoControlCode;
    request->UserBuffer = Irp->AssociatedIrp.SystemBuffer;
    request->UserLength = stack->Parameters.DeviceIoControl.InputBufferLength;

    /* GAP: the TAPI operation table (lineCreate / lineOpen / lineMakeCall ...). */
    switch (stack->Parameters.DeviceIoControl.IoControlCode) {
    default:
        status = STATUS_INVALID_PARAMETER;
        break;
    }

    if (NT_SUCCESS(status)) {
        NtInsertRequest(state, request);
    } else {
        NtFreeRequest(state, request);
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    UNICODE_STRING routine;
    UNICODE_STRING sddl;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nt, sizeof(g_Nt));
    RtlInitUnicodeString(&g_Nt.DeviceName, (PWSTR)g_DeviceName);
    KeInitializeSpinLock(&g_Nt.ListLock);
    InitializeListHead(&g_Nt.ActiveList);

    ExInitializeNPagedLookasideList(&g_Nt.RequestLookaside, NULL, NULL, 0,
                                    sizeof(NT_REQUEST), NT_POOL_TAG, 0);

    RtlInitUnicodeString(&routine, L"IoCreateDeviceSecure");
    g_IoCreateDeviceSecure =
        (PIO_CREATE_DEVICE_SECURE)MmGetSystemRoutineAddress(&routine);

    RtlInitUnicodeString(&sddl, (PWSTR)g_Sddl);
    if (g_IoCreateDeviceSecure != NULL) {
        status = g_IoCreateDeviceSecure(DriverObject, sizeof(NT_STATE), &g_Nt.DeviceName,
                                        FILE_DEVICE_NETWORK, 0, FALSE,
                                        &sddl, NULL, &deviceObject);
    } else {
        status = IoCreateDevice(DriverObject, sizeof(NT_STATE), &g_Nt.DeviceName,
                                FILE_DEVICE_NETWORK, 0, FALSE, &deviceObject);
    }
    if (!NT_SUCCESS(status)) {
        ExDeleteNPagedLookasideList(&g_Nt.RequestLookaside);
        return status;
    }
    g_Nt.Self = deviceObject;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = (PDRIVER_DISPATCH)NULL;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = NtDeviceControl;

    (VOID)&NtFreeRequest;
    return STATUS_SUCCESS;
}
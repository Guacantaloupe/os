/*
 * kbldfltr.c — Clean-room C reimplementation of Microsoft's kbldfltr.sys
 *              (keyboard layout filter)
 *
 * Methodology: import table + string table driven. No Microsoft source or
 * decompiler output used. Evidence: ../../analysis/kbldfltr_analysis.md
 *
 * What the driver is: a thin KMDF driver that publishes a control device for
 * keyboard-layout filtering and traces switches through ETW. The string table
 * gives the whole surface:
 *
 *     \Device\KbldFltr  + \DosDevices\KbldFltr
 *     D:P(A;;GA;;;SY)                                          (control device)
 *     D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)  (second object)
 *
 * Its seven imports confirm that nothing else happens here: no keyboard class
 * or I/O imports at all - only EtwRegister/EtwWrite/EtwUnregister, the pool
 * pair, one string copy and DbgPrintEx. The 7479 bytes of .text are mostly
 * KMDF class-library and mencoder ETW expansions.
 *
 * Documented gaps (marked inline):
 *  - Which object the second SDDL applies to (device interface vs registry key).
 *  - What triggers a layout switch (IOCTL vs registry notification).
 *  - The ETW event ids and payloads.
 *  - How it interacts with kbdclass / kbdlayout.
 */

#include <ddk/ntddk.h>

#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define KB_POOL_TAG 0x644c624bu   /* 'kblD' */

/* Observed names and security descriptors. */
static const WCHAR g_DeviceName[] = L"\\Device\\KbldFltr";
static const WCHAR g_LinkName[]   = L"\\DosDevices\\KbldFltr";
static const WCHAR g_DeviceSddl[] = L"D:P(A;;GA;;;SY)";
static const WCHAR g_ObjectSddl[] =
    L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)";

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

typedef struct _KB_STATE {
    PDEVICE_OBJECT  Self;
    UNICODE_STRING  DeviceName;
    UNICODE_STRING  LinkName;
    ULONGLONG       EtwHandle;
} KB_STATE, *PKB_STATE;

/* ------------------------------------------------------------------ */
/* Device                                                              */
/* ------------------------------------------------------------------ */

static NTSTATUS
KbCreateControlDevice(_In_ PDRIVER_OBJECT DriverObject, _Out_ PKB_STATE *StateOut)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PKB_STATE state;
    UNICODE_STRING sddl;
    NTSTATUS status;

    RtlInitUnicodeString(&sddl, (PWSTR)g_DeviceSddl);
    if (g_IoCreateDeviceSecure != NULL) {
        status = g_IoCreateDeviceSecure(DriverObject, sizeof(KB_STATE), NULL,
                                        FILE_DEVICE_KEYBOARD, 0, FALSE,
                                        &sddl, NULL, &deviceObject);
    } else {
        status = IoCreateDevice(DriverObject, sizeof(KB_STATE), NULL,
                                FILE_DEVICE_KEYBOARD, 0, FALSE, &deviceObject);
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }

    state = (PKB_STATE)deviceObject->DeviceExtension;
    RtlZeroMemory(state, sizeof(*state));
    state->Self = deviceObject;

    RtlInitUnicodeString(&state->DeviceName, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&state->LinkName, (PWSTR)g_LinkName);

    status = IoCreateSymbolicLink(&state->LinkName, &state->DeviceName);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(deviceObject);
        return status;
    }

    /* GAP: the second SDDL is applied to a second object in the original
     * (device interface or registry key); the text is kept as evidence. */
    (VOID)g_ObjectSddl;

    *StateOut = state;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
KbDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the layout-switch IOCTL (none of its code is visible in the
     * imports; everything goes through the KMDF queue in the original). */
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

static PKB_STATE g_KbState;

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING routine;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlInitUnicodeString(&routine, L"IoCreateDeviceSecure");
    g_IoCreateDeviceSecure =
        (PIO_CREATE_DEVICE_SECURE)MmGetSystemRoutineAddress(&routine);

    status = KbCreateControlDevice(DriverObject, &g_KbState);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    DriverObject->MajorFunction[IRP_MJ_CREATE] = KbDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KbDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = KbDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = KbDispatch;

    /* ETW registration is the driver's other observable behaviour. */
    (VOID)&g_KbState->EtwHandle;
    return STATUS_SUCCESS;
}
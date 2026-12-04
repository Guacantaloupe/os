/*
 * tdi.c — Clean-room C reimplementation of Microsoft's tdi.sys
 *           ("TDI Wrapper" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "TDI Wrapper"; no service group; two DLLs - ntoskrnl
 *    and NDIS. The string table is nearly empty: \Linkage and the Services\ path
 *    prefix. That is all this driver needs to say about itself.
 * 2. This is not a device driver, it is the TDI LIBRARY. Three drivers already
 *    analysed here import it: netbios (2 functions), tdx (9 functions) and afd
 *    (the TDI request builders). Importing a handful of Tdi* entry points buys a
 *    driver the whole TDI semantic - that is what "Wrapper" means.
 * 3. Its own mechanism:
 *      NDIS is the only lower dependency, which is why TDI survived into the WFP
 *          era: a TDI request still ends up as NDIS work underneath.
 *      the reserved-mapping set (MmAllocateMappingAddress,
 *          MmMapLockedPagesWithReservedMapping, MmUnmapReservedMapping,
 *          MmFreeMappingAddress) plus IoBuildPartialMdl - same technique lltdio
 *          uses, and here it is how a TDI request's scattered MDLs are assembled
 *          into one contiguous range.
 *      the \Linkage registry key - TDI binding is registry-declared, not
 *          API-declared: a service lists in Linkage which adapters it binds to.
 *      IoIs32bitProcess and RtlxAnsiStringToUnicodeSize - a TDI request carries
 *          pointers, so the caller's width matters.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full TdiBuild* export list and each request structure.
 *  - How a TDI request is translated into NDIS work.
 *  - Linkage parsing and the bind state machine.
 *  - The reserved mapping size and reuse policy.
 *  - The export table (only the import table was captured this round).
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
NTKERNELAPI PVOID NTAPI MmAllocateMappingAddress(_In_ SIZE_T NumberOfBytes, _In_ ULONG PoolTag);
NTKERNELAPI VOID NTAPI MmFreeMappingAddress(_In_ PVOID BaseAddress, _In_ ULONG PoolTag);


#define TD_POOL_TAG 0x69646474u   /* 'tddi' */
#define TD_MAPPING_BYTES 0x4000
#define TD_MAX_BINDINGS 32

/* Observed strings. */
static const WCHAR g_ServicesPrefix[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\";
static const WCHAR g_LinkageValue[] = L"\\Linkage";

/* One registry-declared binding: a service bound to an adapter. */
typedef struct _TD_BINDING {
    UNICODE_STRING ServiceName;
    UNICODE_STRING AdapterName;         /* from Linkage\Bind / Export */
    BOOLEAN         Bound;
} TD_BINDING, *PTD_BINDING;

typedef struct _TD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PVOID           MappingAddress;     /* MmAllocateMappingAddress */
    TD_BINDING      Bindings[TD_MAX_BINDINGS];
    ULONG           BindingCount;
    EX_RUNDOWN_REF  Rundown;
} TD_STATE, *PTD_STATE;

static TD_STATE g_Td;

/* ------------------------------------------------------------------ */
/* Reserved mapping                                                  */
/* ------------------------------------------------------------------ */

/*
 * A TDI request carries a buffer described by several MDLs; the request is built
 * in ONE contiguous range, so a mapping address is reserved once and the MDLs are
 * mapped into it.
 * GAP: the reservation size and how many can be in flight.
 */
static NTSTATUS
TdInitializeMapping(_Inout_ PTD_STATE State)
{
    State->MappingAddress = MmAllocateMappingAddress(TD_MAPPING_BYTES, TD_POOL_TAG);
    return (State->MappingAddress != NULL) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static PVOID
TdMapRequestBuffer(_In_ PTD_STATE State, _In_ PMDL Mdl)
{
    if (State->MappingAddress == NULL || Mdl == NULL) {
        return NULL;
    }
    return MmMapLockedPagesWithReservedMapping(State->MappingAddress, TD_POOL_TAG, Mdl, 0);
}

static VOID
TdUnmapRequestBuffer(_In_ PTD_STATE State, _In_ PVOID Mapped)
{
    if (State->MappingAddress == NULL || Mapped == NULL) {
        return;
    }
    MmUnmapReservedMapping(Mapped, TD_POOL_TAG, State->MappingAddress);
}

/* ------------------------------------------------------------------ */
/* Linkage                                                           */
/* ------------------------------------------------------------------ */

/*
 * TDI binding is declared in the registry, not through an API: a service's
 * Linkage subkey lists the adapters it binds to. Parsing that is how this driver
 * knows what is bound to what.
 * GAP: the exact value names under Linkage and the bind ordering.
 */
static NTSTATUS
TdAddBinding(_Inout_ PTD_STATE State, _In_ PCWSTR ServiceName, _In_ PCWSTR AdapterName)
{
    KIRQL irql;
    PTD_BINDING binding;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->BindingCount >= TD_MAX_BINDINGS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    binding = &State->Bindings[State->BindingCount++];
    RtlZeroMemory(binding, sizeof(*binding));
    RtlInitUnicodeString(&binding->ServiceName, (PWSTR)ServiceName);
    RtlInitUnicodeString(&binding->AdapterName, (PWSTR)AdapterName);
    binding->Bound = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ServicesPrefix;
    (VOID)g_LinkageValue;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Request entry points                                              */
/* ------------------------------------------------------------------ */

/*
 * The exported TdiBuild* family constructs the requests that afd, tdx and netbios
 * consume. Only the shape of one constructor is reproduced here; the rest are the
 * gap above.
 */
static NTSTATUS
TdBuildRequest(_In_ PTD_STATE State, _In_ PVOID Request, _In_ UCHAR MajorFunction,
               _In_ PIRP Irp, _In_ PVOID DeviceObject)
{
    UNREFERENCED_PARAMETER(State);
    UNREFERENCED_PARAMETER(Request);
    UNREFERENCED_PARAMETER(MajorFunction);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(DeviceObject);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TdDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
TdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Td, sizeof(g_Td));
    KeInitializeSpinLock(&g_Td.Lock);
    ExInitializeRundownProtection(&g_Td.Rundown);

    status = IoCreateDevice(DriverObject, sizeof(TD_STATE), NULL,
                            FILE_DEVICE_TRANSPORT, FILE_DEVICE_SECURE_OPEN,
                            FALSE, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    (VOID)TdInitializeMapping(&g_Td);
    (VOID)TdAddBinding(&g_Td, L"Tcpip", L"\\Device\\{00000000-0000-0000-0000-000000000000}");

    (VOID)&TdMapRequestBuffer;
    (VOID)&TdUnmapRequestBuffer;
    (VOID)&TdBuildRequest;
    (VOID)IoIs32bitProcess;
    (VOID)IofCallDriver;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = TdDeviceControl;
    return STATUS_SUCCESS;
}
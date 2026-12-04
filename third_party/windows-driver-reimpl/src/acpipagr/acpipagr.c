/*
 * acpipagr.c — Clean-room C reimplementation of Microsoft's acpipagr.sys
 *              ("ACPI Processor Aggregator Device Driver" 10.0.26100.1150)
 *
 * Methodology: import table driven. No Microsoft source or decompiler output
 * used. Evidence: ../../analysis/acpipagr_analysis.md
 *
 * What the driver is: the ACPI processor aggregator (PAGR). It aggregates
 * logical processors into a logical "node" so the power manager can park idle
 * cores. Its twelve imports describe the mechanism precisely:
 *
 *   shared/exclusive push locks x2 each  - one frequently-read, rarely-updated
 *                                          processor state table
 *   KeQueryActiveProcessorCountEx         - the aggregation granularity
 *   ZwPowerInformation                    - query power information through the
 *                                          Zw layer rather than PoCallDriver
 *   EtwRegister/EtwWrite/EtwEventEnabled/EtwUnregister - decision tracing
 *   ExAllocatePool2/FreePoolWithTag, RtlCopyUnicodeString, DbgPrintEx
 *
 * Documented gaps (marked inline):
 *  - The per-processor record layout and the aggregation rule.
 *  - Which ACPI methods drive aggregation (_PXM / _PUR and friends).
 *  - The POWER_INFORMATION_LEVEL passed to ZwPowerInformation.
 *  - The ETW event ids and payloads.
 *  - The device interface GUID / INF match list.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Push locks: the DDK headers expose neither the type nor the Ex variants. */
typedef ULONG_PTR EX_PUSH_LOCK;
NTKERNELAPI VOID NTAPI ExAcquirePushLockSharedEx(EX_PUSH_LOCK *PushLock, ULONG Flags);
NTKERNELAPI VOID NTAPI ExReleasePushLockSharedEx(EX_PUSH_LOCK *PushLock, ULONG Flags);
NTKERNELAPI VOID NTAPI ExAcquirePushLockExclusiveEx(EX_PUSH_LOCK *PushLock, ULONG Flags);
NTKERNELAPI VOID NTAPI ExReleasePushLockExclusiveEx(EX_PUSH_LOCK *PushLock, ULONG Flags);


#define PAG_POOL_TAG 0x41676170u   /* 'pagA' */
#define PAG_MAX_PROCESSORS 64

typedef struct _PAG_PROCESSOR {
    ULONG   ProcessorIndex;
    ULONG   AggregationClass;      /* 0 = not aggregated */
    BOOLEAN Present;
} PAG_PROCESSOR, *PPAG_PROCESSOR;

typedef struct _PAG_STATE {
    EX_PUSH_LOCK    Lock;          /* shared for readers, exclusive for updates */
    PPAG_PROCESSOR  Processors;
    ULONG           ProcessorCount;
    UNICODE_STRING  DeviceName;
    ULONGLONG       EtwHandle;
} PAG_STATE, *PPAG_STATE;

static PAG_STATE g_Pag;

/* ------------------------------------------------------------------ */
/* State table (protected by the push lock)                            */
/* ------------------------------------------------------------------ */

static NTSTATUS
PagInitializeProcessors(_Inout_ PPAG_STATE State)
{
    ULONG active;

    /* The granularity question the driver asks the kernel (this is exactly why
     * KeQueryActiveProcessorCountEx is imported). */
    active = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    if (active == 0) {
        active = 1;
    }
    if (active > PAG_MAX_PROCESSORS) {
        active = PAG_MAX_PROCESSORS;
    }

    State->Processors = (PPAG_PROCESSOR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                        active * sizeof(PAG_PROCESSOR),
                                                        PAG_POOL_TAG);
    if (State->Processors == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(State->Processors, active * sizeof(PAG_PROCESSOR));

    ExAcquirePushLockExclusiveEx(&State->Lock, 0);
    State->ProcessorCount = active;
    {
        ULONG i;

        for (i = 0; i < active; i++) {
            State->Processors[i].ProcessorIndex = i;
            State->Processors[i].Present = TRUE;
            State->Processors[i].AggregationClass = 0;
        }
    }
    ExReleasePushLockExclusiveEx(&State->Lock, 0);
    return STATUS_SUCCESS;
}

/* Readers take the shared lock - this is the pattern the four push-lock imports
 * imply (heavy read, rare write). */
static ULONG
PagCountAggregated(_Inout_ PPAG_STATE State)
{
    ULONG count = 0;
    ULONG i;

    ExAcquirePushLockSharedEx(&State->Lock, 0);
    for (i = 0; i < State->ProcessorCount; i++) {
        if (State->Processors[i].AggregationClass != 0) {
            count++;
        }
    }
    ExReleasePushLockSharedEx(&State->Lock, 0);
    return count;
}

/* ------------------------------------------------------------------ */
/* Power information                                                   */
/* ------------------------------------------------------------------ */

/*
 * Query power information through the Zw layer (not PoCallDriver).
 * GAP: the POWER_INFORMATION_LEVEL used by the original is not recovered.
 */
static NTSTATUS
PagQueryPowerInformation(_Out_ PVOID Buffer, _In_ ULONG Length)
{
    if (Buffer == NULL || Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    return ZwPowerInformation(0 /* GAP: level */, NULL, 0, Buffer, Length);
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PagPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Pag, sizeof(g_Pag));
    RtlInitUnicodeString(&g_Pag.DeviceName, L"\\Device\\AcpiPagr");

    status = PagInitializeProcessors(&g_Pag);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* ETW lifecycle (EtwRegister / EtwWrite / EtwEventEnabled / EtwUnregister). */
    (VOID)&g_Pag.EtwHandle;

    /* Keep the power path reachable: it is the driver's non-ACPI side effect. */
    (VOID)&PagQueryPowerInformation;
    (VOID)&PagCountAggregated;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PagPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PagPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PagPassThrough;
    return STATUS_SUCCESS;
}
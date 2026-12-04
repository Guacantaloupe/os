/*
 * hvcrash.c — Clean-room C reimplementation of Microsoft's hvcrash.sys
 *              ("Hyper-V Crashdump" 10.0.26100.3912)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Hyper-V Crashdump"; three DLLs - ntoskrnl, HAL and
 *    WDFLDR (KMDF). Strings: \Device\HvCrashDump and DebugFlags.
 * 2. dumpata (last round) solved "how does a PHYSICAL machine write its dump". A
 *    virtual machine has a different problem: the guest's disk is virtual (VHD/VHDX)
 *    and may live on remote storage, so writing it needs the whole storage stack -
 *    vhdmp, storvsc, storport - none of which is available at crash time. A guest
 *    therefore CANNOT reliably write its own dump.
 *    The solution is to hand the memory image to the HYPERVISOR. hvcrash passes the
 *    guest's physical memory out through the Hyper-V crash interface, and the host -
 *    which still has a working storage stack and a real disk - writes it.
 *    The HAL import fits: physical memory access and the hypercall interface.
 * 3. Consider the other cross-boundary drivers in this project: wudfpf (kernel to
 *    user mode, both ways), ksecdd (kernel to lsass, request/response), msrpc
 *    (kernel to user-mode RPC, request/response). hvcrash is the first that is
 *    ONE-WAY: hand the image out and that is the end of the guest's involvement.
 * 4. The general principle: a crash dump is about preserving the scene under the
 *    worst conditions, and each layer of virtualisation makes those conditions worse.
 *    Physical machine: dumpata writes directly with PIO. Virtual machine: cannot
 *    write, so hands over to the hypervisor. Nested virtualisation: hands over to the
 *    next layer up. hvcrash is one link in that degradation chain.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The exact hypervisor interface call.
 *  - Which memory ranges are chosen and in what order.
 *  - The bits in DebugFlags.
 *  - The interface to crashdmp.
 *  - The format the host writes.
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

#define HC_POOL_TAG 0x72637668u   /* 'hvcr' */
#define HC_MAX_RANGES 16

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\HvCrashDump";
static const WCHAR g_ValueDebugFlags[] = L"DebugFlags";

/* One physical range to hand over. Paged memory is never included for the same
 * reason dumpata never touches it. */
typedef struct _HC_RANGE {
    ULONG64 PhysicalBase;
    ULONG64 Length;
    BOOLEAN Included;
} HC_RANGE, *PHC_RANGE;

typedef struct _HC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    HC_RANGE        Ranges[HC_MAX_RANGES];
    ULONG           RangeCount;
    ULONG64         BytesHandedOver;
    ULONG           DebugFlags;
    BOOLEAN         HypervisorPresent;
    BOOLEAN         HandoffComplete;
    EX_RUNDOWN_REF  Rundown;
} HC_STATE, *PHC_STATE;

static HC_STATE g_Hc;

/* ------------------------------------------------------------------ */
/* Range selection                                                   */
/* ------------------------------------------------------------------ */

/*
 * Only physical ranges are candidates. A guest's "physical" addresses are its GPA
 * space, which the hypervisor maps to real memory - so the range list is in GPA
 * terms, not host terms.
 * GAP: which ranges matter and whether some are skipped for size reasons.
 */
static NTSTATUS
HcAddRange(_Inout_ PHC_STATE State, _In_ ULONG64 Base, _In_ ULONG64 Length,
           _In_ BOOLEAN Included)
{
    KIRQL irql;
    PHC_RANGE range;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RangeCount >= HC_MAX_RANGES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    range = &State->Ranges[State->RangeCount++];
    RtlZeroMemory(range, sizeof(*range));
    range->PhysicalBase = Base;
    range->Length = Length;
    range->Included = Included;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Handoff                                                           */
/* ------------------------------------------------------------------ */

/*
 * The one-way handoff: the guest offers the ranges and is done. If there is no
 * hypervisor this driver has nothing to do, and saying NOT_SUPPORTED is the honest
 * answer rather than pretending to dump.
 * GAP: the hypercall that actually transfers each range.
 */
static NTSTATUS
HcHandoff(_Inout_ PHC_STATE State)
{
    ULONG i;

    if (!State->HypervisorPresent) {
        return STATUS_NOT_SUPPORTED;
    }
    if (State->HandoffComplete) {
        return STATUS_UNSUCCESSFUL;         /* only once */
    }

    for (i = 0; i < State->RangeCount; i++) {
        PHC_RANGE range = &State->Ranges[i];

        if (!range->Included) {
            continue;
        }
        /* GAP: the actual transfer. */
        State->BytesHandedOver += range->Length;
    }

    State->HandoffComplete = TRUE;
    (VOID)g_ValueDebugFlags;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Hc, sizeof(g_Hc));
    KeInitializeSpinLock(&g_Hc.Lock);
    ExInitializeRundownProtection(&g_Hc.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hc.Self = deviceObject;

    /* Whether a hypervisor is present decides whether this driver does anything at
     * all. GAP: the CPUID/CP uid probe that answers it. */
    g_Hc.HypervisorPresent = TRUE;
    g_Hc.DebugFlags = 0;

    (VOID)HcAddRange(&g_Hc, 0, 0x100000, TRUE);       /* low 1 MiB */
    (VOID)HcAddRange(&g_Hc, 0x100000, 0x10000000, TRUE);
    (VOID)HcHandoff(&g_Hc);

    (VOID)g_DeviceName;
    /* KMDF registration is a GAP: wdf.h is not in this header set, so
     * WdfDriverCreate / WdfDeviceCreate are recorded rather than approximated. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HcPassThrough;
    return STATUS_SUCCESS;
}
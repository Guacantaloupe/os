/*
 * arcsas.c — Clean-room C reimplementation of Adaptec's arcsas.sys
 *             ("Adaptec SAS RAID WS03 Driver", 130 KB, 7.5.0.32048)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Adaptec SAS RAID WS03 Driver", vendor "PMC-Sierra, Inc.", copyright 2014, version 7.5.0.32048 with build stamp
 *    NT.150223-1854 (23 February 2015). Only storport is imported. The string table holds exactly one message: "Adapter does not support
 *    4GB window".
 * 2. WS03 means the code line began with Windows Server 2003, and the build date shows it was maintained until 2015 - a 2003-era driver
 *    kept alive for twelve years. It sits at the opposite end of the age spectrum from storahci's modern implementation, and at the newer
 *    end of a lineage that starts with lsi_sas on NT 4.
 * 3. The vendor name is already two acquisitions out of date, which is the most interesting thing about this file. Adaptec's RAID business
 *    went to PMC-Sierra in 2010 and PMC-Sierra to Microsemi in 2016 - and SmartSAMD (round 310) is signed by Microsemi while this is
 *    signed by PMC-Sierra. So this project now holds three names for one company: Adaptec in the product name (1981-2010), PMC-Sierra in
 *    the signature (2010-2016), Microsemi in the newer driver. A merger chain recorded in driver metadata, not by design but because a
 *    signature only changes when a driver is rebuilt.
 * 4. The single message is a 32-bit DMA limitation: this adapter can only address physical memory below 4 GB. On a machine with more
 *    memory, a transfer to a buffer above the line cannot be done by the hardware, so the driver must bounce it through a temporary buffer
 *    under 4 GB at the cost of an extra copy. The message is a warning that this is happening. Note that whether it happens at all depends
 *    on whether the system has an IOMMU, which can make a 32-bit device see any address - the only place in this project where a 32-bit
 *    addressing limit is recorded.
 * 5. The name itself is archaeology: arc stands for Adaptec RAID Controller, and the file, service and registry key are all called arcsas
 *    because renaming them would break every deployed system. So the fossil layers here are corporate rather than technical - the same
 *    pattern as bthmodem's internal msports name, except what is sedimented is company history.
 * 6. Nine RAID drivers now: lsi_sas from NT 4, nvraid and nvstor from NVIDIA, this one from the WS03 line, megasas2i, megasas35i,
 *    percsas3i, mpi3drvi and SmartSAMD - four vendors, five code lines, twenty years, and eight of the nine on Storport. And note that this
 *    and SmartSAMD are two generations of the SAME company's products, their names stuck at opposite ends of the acquisition chain.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The Adaptec command interface.
 *  - RAID management IOCTLs.
 *  - Bounce buffer implementation.
 *  - Hot spare and rebuild.
 *  - The storport interface.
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

#define AS_POOL_TAG 0x73637261u   /* 'arcs' */
#define AS_MAX_ARRAYS 4
#define AS_4GB 0x100000000ULL     /* the addressing line this adapter cannot cross */

/* The only string the image has besides its version resource. */
static const WCHAR g_MsgNo4GbWindow[] = L"Adapter does not support 4GB window";
static const WCHAR g_ProductName[] = L"Adaptec RAID Controller";
static const WCHAR g_VendorName[] = L"PMC-Sierra, Inc.";          /* the 2010-2016 owner */
static const WCHAR g_Copyright[] = L"Copyright 2014 PMC-Sierra, Inc. All rights reserved.";
static const WCHAR g_BuildStamp[] = L"7.5.0.32048 (NT.150223-1854)";

/* The RAID levels an Adaptec controller offers. */
typedef enum _AS_RAID {
    AsRaid0 = 0,
    AsRaid1,
    AsRaid5,
    AsRaid6,
    AsRaid10,
    AsRaid50,
    AsRaid60
} AS_RAID;

typedef struct _AS_ARRAY {
    ULONG       ArrayId;
    AS_RAID     Level;
    ULONG       MemberCount;
    ULONG64     CapacityBytes;
    ULONG       Rebuilds;
    BOOLEAN     Degraded;
    BOOLEAN     HasHotSpare;
} AS_ARRAY, *PAS_ARRAY;

typedef struct _AS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AS_ARRAY        Arrays[AS_MAX_ARRAYS];
    ULONG           ArrayCount;
    BOOLEAN         FourGbLimit;        /* 32-bit DMA: addresses only below 4 GB */
    ULONG           BounceBuffers;      /* how often a transfer had to be copied down */
    ULONG           Transfers;
    ULONG           LimitWarnings;
    EX_RUNDOWN_REF  Rundown;
} AS_STATE, *PAS_STATE;

static AS_STATE g_As;

/* ------------------------------------------------------------------ */
/* Arrays                                                            */
/* ------------------------------------------------------------------ */

static NTSTATUS
AsCreateArray(_Inout_ PAS_STATE State, _In_ AS_RAID Level, _In_ ULONG MemberCount,
              _In_ ULONG64 CapacityBytes, _Out_ PULONG ArrayId)
{
    KIRQL irql;
    PAS_ARRAY array;

    if (Level > AsRaid60 || MemberCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ArrayCount >= AS_MAX_ARRAYS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    array = &State->Arrays[State->ArrayCount++];
    RtlZeroMemory(array, sizeof(*array));
    array->ArrayId = State->ArrayCount;
    array->Level = Level;
    array->MemberCount = MemberCount;
    array->CapacityBytes = CapacityBytes;
    KeReleaseSpinLock(&State->Lock, irql);

    *ArrayId = array->ArrayId;
    return STATUS_SUCCESS;
}

static NTSTATUS
AsRebuild(_Inout_ PAS_STATE State, _In_ ULONG ArrayId)
{
    ULONG i;

    for (i = 0; i < State->ArrayCount; i++) {
        PAS_ARRAY array = &State->Arrays[i];

        if (array->ArrayId != ArrayId) {
            continue;
        }
        if (array->HasHotSpare) {
            array->Degraded = FALSE;    /* the spare takes over immediately */
        }
        array->Rebuilds++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* DMA addressing                                                    */
/* ------------------------------------------------------------------ */

/*
 * The adapter addresses only the low 4 GB. A transfer aimed above that line has to be copied through a temporary buffer underneath it, which
 * costs an extra copy - and this driver says so, once, because silence would leave the performance loss unexplained. An IOMMU can hide the
 * limitation entirely, in which case no bounce is needed.
 * GAP: the scatter-gather list handling and the bounce buffer allocation.
 */
static NTSTATUS
AsMapTransfer(_Inout_ PAS_STATE State, _In_ ULONG64 PhysicalAddress, _In_ ULONG Length,
              _Out_ PBOOLEAN Bounced)
{
    *Bounced = FALSE;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    State->Transfers++;

    if (State->FourGbLimit && (PhysicalAddress + Length) > AS_4GB) {
        /* Above the line: copy down, transfer, copy back. */
        State->BounceBuffers++;
        State->LimitWarnings++;
        *Bounced = TRUE;
        (VOID)g_MsgNo4GbWindow;
        return STATUS_SUCCESS;
    }
    return STATUS_SUCCESS;
}

static VOID
AsDetectAddressing(_Inout_ PAS_STATE State, _In_ BOOLEAN Supports64Bit, _In_ BOOLEAN IommuPresent)
{
    /* With an IOMMU the device can be given any address, so the limit stops mattering. */
    State->FourGbLimit = (Supports64Bit || IommuPresent) ? FALSE : TRUE;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG arrayId = 0;
    BOOLEAN bounced = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_As, sizeof(g_As));
    KeInitializeSpinLock(&g_As.Lock);
    ExInitializeRundownProtection(&g_As.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_As.Self = deviceObject;

    /* A RAID 5 array rebuilt onto a hot spare, then one transfer below 4 GB and one above it. */
    (VOID)AsCreateArray(&g_As, AsRaid5, 3, 512ULL * 1024 * 1024 * 1024, &arrayId);
    AsDetectAddressing(&g_As, FALSE, FALSE);     /* 32-bit adapter, no IOMMU */
    (VOID)AsMapTransfer(&g_As, 0x10000000ULL, 4096, &bounced);   /* below the line */
    (VOID)AsMapTransfer(&g_As, 0x200000000ULL, 4096, &bounced);  /* must be bounced */
    (VOID)AsRebuild(&g_As, arrayId);

    (VOID)g_ProductName;
    (VOID)g_VendorName;
    (VOID)g_Copyright;
    (VOID)g_BuildStamp;

    /* The Adaptec command interface, the RAID IOCTLs and the storport callbacks are GAPs: Adaptec never published the register interface and
     * there are no public symbols, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AsPassThrough;
    return STATUS_SUCCESS;
}
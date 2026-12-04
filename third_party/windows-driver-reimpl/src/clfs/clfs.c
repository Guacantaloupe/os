/*
 * clfs.c — Clean-room C reimplementation of Microsoft's clfs.sys
 *          ("Common Log File System Driver", 571 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Common Log File System Driver"; three DLLs - ntoskrnl, HAL and cng. Strings name the three access paths, \??\LOG:,
 *    LOGAPI: and \CLFSAPI, plus %BLF%: and Container.
 * 2. CLFS provides one abstraction: a log made of several containers, records appended to it, readable back by log sequence number. TxF uses it,
 *    so does the registry for transactions, so does srv2 for durable handles and oplocks, and the API is even open to user mode.
 * 3. %BLF%: is the Base Log File - the metadata file recording the container list, the current LSN range and the log's state - and the format is a
 *    virtual file name rather than a path, which is CLFS's naming habit. The three prefixes give three entry points: \??\LOG: for kernel access,
 *    LOGAPI: for the user-mode API and \CLFSAPI as the device name.
 * 4. The cng import is integrity. A log that can be edited is a log that can forge a committed transaction, so blocks carry hashes and cng supplies
 *    SHA-256. Log integrity as a prerequisite rather than a nicety - the fifth use of hashing-for-integrity in this project.
 * 5. The design value of a COMMON log is that correct logging is genuinely hard: space has to be reused circularly, crash recovery has to know where
 *    to resume, concurrent appends have to be ordered, and records must reach disk before whatever depends on them. Every component rewriting that
 *    would get it wrong, so it is written once - the same pattern as rdbss with five redirectors and storport with eight or more RAID drivers. Do
 *    the hard part once.
 * 6. Exposing a log as a FILE, reachable through \??\LOG:, is an architectural choice with a cost: ordinary file operations can now damage the log,
 *    so CLFS must defend against that. It is the mirror image of /proc - Linux turns devices into files while Windows turns logs into files, and
 *    either way the thing exposes itself to the risks of the shape it borrowed.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The BLF format.
 *  - Container management.
 *  - LSN allocation.
 *  - Crash recovery.
 *  - The TxF and TxR interfaces.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_LOG_FULL
#define STATUS_LOG_FULL ((NTSTATUS)0xC0000154L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define CL_POOL_TAG 0x73666c63u   /* 'clfs' */
#define CL_MAX_CONTAINERS 4
#define CL_MAX_RECORDS 8

/* Observed strings: three entry points and the base log file. */
static const WCHAR g_KernelPrefix[] = L"\\??\\LOG:";
static const WCHAR g_UserPrefix[] = L"LOGAPI:";
static const WCHAR g_UserDevice[] = L"\\CLFSAPI";
static const WCHAR g_BlfFormat[] = L"%BLF%:";
static const WCHAR g_Container[] = L"Container";

/* The consumers of this driver, which is why it exists at all. */
typedef enum _CL_CLIENT {
    ClClientTxf = 0,               /* transactional NTFS */
    ClClientTxr,                   /* transactional registry */
    ClClientSrv2,                  /* durable handles and oplocks */
    ClClientNetlogon
} CL_CLIENT;

/* A container: one physical file backing part of the log. */
typedef struct _CL_CONTAINER {
    ULONG       ContainerId;
    ULONG64     SizeBytes;
    ULONG64     RecordsStored;
    BOOLEAN     Active;
} CL_CONTAINER, *PCL_CONTAINER;

/* A log record, identified by its log sequence number. */
typedef struct _CL_RECORD {
    ULONG64     Lsn;
    ULONG       Length;
    ULONG64     Hash;              /* cng: a record that can be edited can forge a commit */
    CL_CLIENT   Client;
    BOOLEAN     Flushed;
    BOOLEAN     HashValid;
} CL_RECORD, *PCL_RECORD;

typedef struct _CL_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    CL_CONTAINER    Containers[CL_MAX_CONTAINERS];
    ULONG           ContainerCount;
    CL_RECORD       Records[CL_MAX_RECORDS];
    ULONG           RecordCount;
    ULONG64         NextLsn;
    ULONG64         BaseLsn;        /* the oldest record still needed for recovery */
    ULONG           Appends;
    ULONG           Flushes;
    ULONG           HashFailures;
    ULONG           LogFullEvents;
    BOOLEAN         BlfPresent;
    EX_RUNDOWN_REF  Rundown;
} CL_STATE, *PCL_STATE;

static CL_STATE g_Cl;

/* ------------------------------------------------------------------ */
/* Containers                                                        */
/* ------------------------------------------------------------------ */

/*
 * A log spans several containers so it can grow without a single file needing to be preallocated at maximum size, and so old records can be
 * retired by archiving a whole container.
 * GAP: the container file creation and the BLF update.
 */
static NTSTATUS
ClAddContainer(_Inout_ PCL_STATE State, _In_ ULONG64 SizeBytes, _Out_ PULONG ContainerId)
{
    KIRQL irql;
    PCL_CONTAINER container;

    if (SizeBytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ContainerCount >= CL_MAX_CONTAINERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    container = &State->Containers[State->ContainerCount++];
    RtlZeroMemory(container, sizeof(*container));
    container->ContainerId = State->ContainerCount;
    container->SizeBytes = SizeBytes;
    container->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *ContainerId = container->ContainerId;
    (VOID)g_BlfFormat;
    (VOID)g_Container;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Records                                                           */
/* ------------------------------------------------------------------ */

/*
 * An append takes the next LSN and the record is hashed as it is written: a log whose contents can be altered proves nothing about what was committed.
 * When the space is exhausted the answer is an honest "log full" rather than silently overwriting records recovery might need.
 * GAP: the actual write, the hash computation and the flush ordering.
 */
static NTSTATUS
ClAppendRecord(_Inout_ PCL_STATE State, _In_ CL_CLIENT Client, _In_ ULONG Length,
               _In_ ULONG64 Hash, _Out_ PULONG64 Lsn)
{
    KIRQL irql;
    PCL_RECORD record;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RecordCount >= CL_MAX_RECORDS) {
        /* Space exhausted: refuse rather than overwrite what recovery may still need. */
        State->LogFullEvents++;
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_LOG_FULL;
    }
    record = &State->Records[State->RecordCount++];
    RtlZeroMemory(record, sizeof(*record));
    record->Lsn = ++State->NextLsn;
    record->Length = Length;
    record->Hash = Hash;
    record->Client = Client;
    record->HashValid = (Hash != 0);
    State->Appends++;
    *Lsn = record->Lsn;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_KernelPrefix;
    (VOID)g_UserPrefix;
    (VOID)g_UserDevice;
    return STATUS_SUCCESS;
}

/*
 * Flush makes records durable in LSN order, because a record that depends on an earlier one must not reach disk first. The base LSN only advances once
 * everything below it is flushed, since that is what recovery can safely discard.
 */
static NTSTATUS
ClFlush(_Inout_ PCL_STATE State, _In_ ULONG64 UpToLsn)
{
    ULONG i;
    ULONG64 highestFlushed = 0;

    for (i = 0; i < State->RecordCount; i++) {
        PCL_RECORD record = &State->Records[i];

        if (record->Lsn > UpToLsn) {
            continue;
        }
        record->Flushed = TRUE;
        if (record->Lsn > highestFlushed) {
            highestFlushed = record->Lsn;
        }
    }
    State->Flushes++;
    if (highestFlushed > State->BaseLsn) {
        State->BaseLsn = highestFlushed;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Integrity                                                         */
/* ------------------------------------------------------------------ */

/*
 * A record whose hash does not match has been altered, and a log with altered records cannot be trusted for recovery at all - so the whole log is
 * suspect rather than just the record.
 */
static NTSTATUS
ClVerifyRecord(_Inout_ PCL_STATE State, _In_ ULONG64 Lsn, _In_ ULONG64 ObservedHash)
{
    ULONG i;

    for (i = 0; i < State->RecordCount; i++) {
        PCL_RECORD record = &State->Records[i];

        if (record->Lsn != Lsn) {
            continue;
        }
        if (!record->HashValid || record->Hash != ObservedHash) {
            State->HashFailures++;
            return STATUS_UNSUCCESSFUL;     /* tampered or corrupt: recovery cannot rely on it */
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Read                                                              */
/* ------------------------------------------------------------------ */

static NTSTATUS
ClReadRecord(_Inout_ PCL_STATE State, _In_ ULONG64 Lsn, _Out_ PULONG Length,
             _Out_ CL_CLIENT* Client)
{
    ULONG i;

    for (i = 0; i < State->RecordCount; i++) {
        PCL_RECORD record = &State->Records[i];

        if (record->Lsn != Lsn) {
            continue;
        }
        if (Lsn < State->BaseLsn) {
            return STATUS_UNSUCCESSFUL;     /* already discarded: below the base LSN */
        }
        *Length = record->Length;
        *Client = record->Client;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* --------------------------------------------------------------- */static NTSTATUS NTAPI
ClPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG containerId = 0;
    ULONG64 lsn = 0;
    ULONG length = 0;
    CL_CLIENT client = ClClientTxf;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Cl, sizeof(g_Cl));
    KeInitializeSpinLock(&g_Cl.Lock);
    ExInitializeRundownProtection(&g_Cl.Rundown);
    g_Cl.BlfPresent = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cl.Self = deviceObject;

    /* A container, two records appended, both flushed, one verified, and a read above the base LSN succeeds while a tampered one fails. */
    (VOID)ClAddContainer(&g_Cl, 64ULL * 1024 * 1024, &containerId);
    (VOID)ClAppendRecord(&g_Cl, ClClientTxf, 256, 0x1111ULL, &lsn);
    (VOID)ClAppendRecord(&g_Cl, ClClientSrv2, 128, 0x2222ULL, &lsn);
    (VOID)ClFlush(&g_Cl, lsn);
    (VOID)ClVerifyRecord(&g_Cl, lsn, 0x2222ULL);
    (VOID)ClVerifyRecord(&g_Cl, lsn, 0x3333ULL);   /* tampered: refused */
    (VOID)ClReadRecord(&g_Cl, lsn, &length, &client);

    /* The BLF format, the container files and the flush ordering are GAPs: the CLFS headers are not in this header set, so they are recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ClPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ClPassThrough;
    return STATUS_SUCCESS;
}
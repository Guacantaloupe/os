/*
 * ntfs.c — Clean-room C reimplementation of Microsoft's ntfs.sys
 *          ("NT File System Driver", 3607 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NT File System Driver"; at 3607 KB it is the fourth largest driver in this project, and it imports EIGHT DLLs including
 *    ext-ms-win-fs-clfs.
 * 2. That CLFS import settles a conclusion from two rounds ago. CLFS was analysed as the log engine beneath TxF, inferred from its consumer list; here
 *    the transaction feature's owner imports CLFS's API set explicitly. The inference, confirmed by the next driver's import table.
 * 3. The $-prefixed strings are internal function names leaked into the image - the clearest case of that in this project. They name the architecture:
 *    ConvertToNonresident, CreateNonresidentWithValue, MapAttributeValue, DeallocateRecord, ChangeAttributeValue, InitializeRecordAllocation.
 *    Resident versus non-resident is the key: a small attribute lives INSIDE its MFT record and a large one moves to external clusters, so
 *    ConvertToNonresident is the operation that upgrades a small file to a large one - and one of the most delicate paths in NTFS, since it allocates,
 *    updates the record and may have to roll back.
 * 4. NTFS's real abstraction is not the file but the ATTRIBUTE. A file is a set of attributes, one of which is its content, so the content stream, extra
 *    streams, a directory's B+ tree and its security descriptor are all attributes addressable through ordinary file APIs. udfs does the same thing with
 *    system streams, which makes it a Windows pattern rather than an NTFS quirk.
 * 5. The size comparison is the most telling number here: 447 KB for fastfat, 400 KB for udfs, 439 KB for exfat and 3607 KB for ntfs. Eight times the
 *    code, and every byte of the difference is metadata capability - ACLs, encryption, journaling, compression, sparse files, reparse points and
 *    transactions, each a subsystem in its own right.
 * 6. Six file systems across forty years, about eight megabytes in total, and note that ReFS - still to do - is about the same size as NTFS, 3467 KB
 *    against 3607. Redesigning a modern file system from scratch costs roughly what maintaining an old one has cost, which is the most persuasive
 *    number in this project about software evolution.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full MFT structure.
 *  - Resident to non-resident conversion.
 *  - The B+ tree index.
 *  - Journaling and recovery.
 *  - Compression and sparse files.
 *  - Reparse points.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DISK_FULL
#define STATUS_DISK_FULL ((NTSTATUS)0xC000007FL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define NT_POOL_TAG 0x7366746eu   /* 'ntfs' */
#define NT_MAX_RECORDS 8
#define NT_MAX_ATTRIBUTES 4        /* per record, for the skeleton */
#define NT_RESIDENT_LIMIT 256      /* beyond this an attribute must become non-resident */

/* Observed strings: internal function names, which name the architecture. */
static const WCHAR g_FnChangeValue[] = L"\\$ChangeAttributeValue";
static const WCHAR g_FnChangeValue2[] = L"\\$ChangeAttributeValue2";
static const WCHAR g_FnCommonCleanup[] = L"\\$CommonCleanup";
static const WCHAR g_FnConvertNonresident[] = L"\\$ConvertToNonresident";
static const WCHAR g_FnCreateNonresident[] = L"\\$CreateNonresidentWithValue";
static const WCHAR g_FnDeallocateRecord[] = L"\\$DeallocateRecord";
static const WCHAR g_FnDeleteAllocation[] = L"\\$DeleteAllocationFromRecord";
static const WCHAR g_FnDirectory[] = L"\\$Directory";
static const WCHAR g_FnInitRecordAllocation[] = L"\\$InitializeRecordAllocation";
static const WCHAR g_FnMapAttributeValue[] = L"\\$MapAttributeValue";

/* Is the attribute's value inside its MFT record or out in clusters? */
typedef enum _NT_RESIDENCY {
    NtResident = 0,                 /* small: lives inside the record */
    NtNonResident                   /* large: lives in allocated clusters */
} NT_RESIDENCY;

typedef struct _NT_ATTRIBUTE {
    ULONG           Type;           /* $DATA, $INDEX_ALLOCATION, $SECURITY_DESCRIPTOR... */
    NT_RESIDENCY    Residency;
    ULONG64         ValueLength;
    ULONG64         FirstCluster;   /* meaningful only when non-resident */
    ULONG           ClustersAllocated;
    BOOLEAN         Compressed;
    BOOLEAN         Sparse;
    BOOLEAN         Valid;
} NT_ATTRIBUTE, *PNT_ATTRIBUTE;

/* An MFT record: one per file or directory. */
typedef struct _NT_RECORD {
    ULONG64         RecordNumber;
    ULONG           AttributeCount;
    NT_ATTRIBUTE    Attributes[NT_MAX_ATTRIBUTES];
    ULONG           Conversions;    /* resident to non-resident, the delicate path */
    BOOLEAN         InUse;
    BOOLEAN         Directory;      /* a directory carries an $INDEX_ALLOCATION B+ tree */
} NT_RECORD, *PNT_RECORD;

typedef struct _NT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NT_RECORD       Records[NT_MAX_RECORDS];
    ULONG           RecordCount;
    ULONG           ClustersUsed;
    ULONG           ClustersFree;
    ULONG           Conversions;
    ULONG           ConversionFailures;   /* allocation failed mid-conversion: the record must stay consistent */
    ULONG           JournalRecords;
    ULONG           SecurityDescriptors;
    BOOLEAN         JournalAvailable;     /* via CLFS */
    EX_RUNDOWN_REF  Rundown;
} NT_STATE, *PNT_STATE;

static NT_STATE g_Nt;

/* ------------------------------------------------------------------ */
/* Records                                                           */
/* ------------------------------------------------------------------ */

/*
 * One MFT record per file or directory. A directory is the same shape with an $INDEX_ALLOCATION attribute holding its B+ tree, which is why this file
 * system has no separate directory object.
 * GAP: the MFT mirror, the record header and the attribute list for records that overflow.
 */
static NTSTATUS
NtAllocateRecord(_Inout_ PNT_STATE State, _In_ BOOLEAN Directory, _Out_ PULONG64 RecordNumber)
{
    KIRQL irql;
    PNT_RECORD record;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RecordCount >= NT_MAX_RECORDS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_DISK_FULL;
    }
    record = &State->Records[State->RecordCount];
    RtlZeroMemory(record, sizeof(*record));
    record->RecordNumber = State->RecordCount;
    record->Directory = Directory;
    record->InUse = TRUE;
    *RecordNumber = record->RecordNumber;
    State->RecordCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_FnInitRecordAllocation;
    (VOID)g_FnDirectory;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Attributes                                                        */
/* ------------------------------------------------------------------ */

/*
 * The attribute, not the file, is the abstraction: content, extra streams, a directory's index and its security descriptor are all attributes. Map
 * attribute value is therefore the core operation of the whole file system.
 */
static NTSTATUS
NtAddAttribute(_Inout_ PNT_STATE State, _In_ ULONG64 RecordNumber, _In_ ULONG Type,
               _In_ ULONG64 ValueLength, _Out_ PULONG AttributeIndex)
{
    ULONG i;

    for (i = 0; i < State->RecordCount; i++) {
        PNT_RECORD record = &State->Records[i];
        PNT_ATTRIBUTE attribute;

        if (record->RecordNumber != RecordNumber) {
            continue;
        }
        if (record->AttributeCount >= NT_MAX_ATTRIBUTES) {
            /* Real NTFS spills into an $ATTRIBUTE_LIST; this skeleton refuses. */
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        attribute = &record->Attributes[record->AttributeCount];
        RtlZeroMemory(attribute, sizeof(*attribute));
        attribute->Type = Type;
        attribute->ValueLength = ValueLength;
        /* Small values stay inside the record; larger ones must be given clusters. */
        attribute->Residency = (ValueLength <= NT_RESIDENT_LIMIT) ? NtResident : NtNonResident;
        if (attribute->Residency == NtNonResident) {
            if (State->ClustersFree < 1) {
                return STATUS_DISK_FULL;
            }
            attribute->FirstCluster = State->ClustersUsed;
            attribute->ClustersAllocated = 1;
            State->ClustersUsed++;
            State->ClustersFree--;
        }
        attribute->Valid = TRUE;
        *AttributeIndex = record->AttributeCount;
        record->AttributeCount++;
        (VOID)g_FnCreateNonresident;
        (VOID)g_FnMapAttributeValue;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * The conversion is the delicate operation the internal name ConvertToNonresident points at: a resident value must move out to clusters, and if the
 * allocation fails the record has to be left exactly as it was - a half-converted attribute is corruption.
 */
static NTSTATUS
NtConvertToNonResident(_Inout_ PNT_STATE State, _In_ ULONG64 RecordNumber, _In_ ULONG AttributeIndex,
                       _In_ ULONG64 NewLength)
{
    ULONG i;

    for (i = 0; i < State->RecordCount; i++) {
        PNT_RECORD record = &State->Records[i];
        PNT_ATTRIBUTE attribute;

        if (record->RecordNumber != RecordNumber) {
            continue;
        }
        if (AttributeIndex >= record->AttributeCount) {
            return STATUS_INVALID_PARAMETER;
        }
        attribute = &record->Attributes[AttributeIndex];
        if (attribute->Residency == NtNonResident) {
            attribute->ValueLength = NewLength;
            return STATUS_SUCCESS;          /* already out there */
        }
        if (NewLength <= NT_RESIDENT_LIMIT) {
            attribute->ValueLength = NewLength;
            return STATUS_SUCCESS;          /* still small enough to stay resident */
        }

        /* Allocation first: on failure nothing has changed, which is what keeps the record consistent. */
        if (State->ClustersFree < 1) {
            State->ConversionFailures++;
            return STATUS_DISK_FULL;
        }
        if (record->AttributeCount > NT_MAX_ATTRIBUTES) {
            State->ConversionFailures++;
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        attribute->Residency = NtNonResident;
        attribute->ValueLength = NewLength;
        attribute->FirstCluster = State->ClustersUsed;
        attribute->ClustersAllocated = 1;
        State->ClustersUsed++;
        State->ClustersFree--;
        record->Conversions++;
        State->Conversions++;
        (VOID)g_FnConvertNonresident;
        (VOID)g_FnDeallocateRecord;
        (VOID)g_FnChangeValue;
        (VOID)g_FnChangeValue2;
        (VOID)g_FnDeleteAllocation;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
NtMapAttributeValue(_Inout_ PNT_STATE State, _In_ ULONG64 RecordNumber, _In_ ULONG AttributeIndex,
                    _In_ ULONG64 Offset, _Out_ NT_RESIDENCY* Where)
{
    ULONG i;

    for (i = 0; i < State->RecordCount; i++) {
        PNT_RECORD record = &State->Records[i];

        if (record->RecordNumber != RecordNumber) {
            continue;
        }
        if (AttributeIndex >= record->AttributeCount) {
            return STATUS_INVALID_PARAMETER;
        }
        if (Offset > record->Attributes[AttributeIndex].ValueLength) {
            return STATUS_INVALID_PARAMETER;
        }
        *Where = record->Attributes[AttributeIndex].Residency;
        (VOID)g_FnMapAttributeValue;
        (VOID)g_FnCommonCleanup;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Security and journaling                                           */
/* ------------------------------------------------------------------ */

/*
 * A security descriptor is just another attribute, which is why ACLs needed no separate machinery - and why they can be read through ordinary file APIs.
 */
static NTSTATUS
NtSetSecurityAttribute(_Inout_ PNT_STATE State, _In_ ULONG64 RecordNumber, _In_ ULONG64 DescriptorLength)
{
    ULONG attributeIndex = 0;
    NTSTATUS status = NtAddAttribute(State, RecordNumber, 0x50 /* $SECURITY_DESCRIPTOR */,
                                     DescriptorLength, &attributeIndex);

    if (NT_SUCCESS(status)) {
        State->SecurityDescriptors++;
    }
    return status;
}

/*
 * TxF's log lives in CLFS, which this driver reaches through ext-ms-win-fs-clfs. So a transaction commits in another driver entirely - the inference
 * from CLFS's own analysis, confirmed by this import.
 */
static NTSTATUS
NtJournalRecord(_Inout_ PNT_STATE State, _In_ ULONG64 RecordNumber)
{
    if (!State->JournalAvailable) {
        return STATUS_UNSUCCESSFUL;
    }
    State->JournalRecords++;
    (VOID)RecordNumber;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
NtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG64 recordNumber = 0;
    ULONG attributeIndex = 0;
    NT_RESIDENCY where = NtResident;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nt, sizeof(g_Nt));
    KeInitializeSpinLock(&g_Nt.Lock);
    ExInitializeRundownProtection(&g_Nt.Rundown);
    g_Nt.ClustersFree = 1000;
    g_Nt.JournalAvailable = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nt.Self = deviceObject;

    /* A directory record, a small resident stream, a conversion to non-resident, then a security descriptor attribute. */
    (VOID)NtAllocateRecord(&g_Nt, TRUE, &recordNumber);
    (VOID)NtAddAttribute(&g_Nt, recordNumber, 0x80 /* $DATA */, 100, &attributeIndex);
    (VOID)NtConvertToNonResident(&g_Nt, recordNumber, attributeIndex, 4096);
    (VOID)NtMapAttributeValue(&g_Nt, recordNumber, attributeIndex, 2048, &where);
    (VOID)NtSetSecurityAttribute(&g_Nt, recordNumber, 128);
    (VOID)NtJournalRecord(&g_Nt, recordNumber);

    /* The MFT, the attribute list, the B+ tree and the compression engine are GAPs: the NTFS internals are not documented and there are only public
     * symbols for exported routines, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NtPassThrough;
    return STATUS_SUCCESS;
}
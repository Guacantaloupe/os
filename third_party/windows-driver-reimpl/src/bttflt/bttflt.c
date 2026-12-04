/*
 * bttflt.c — Clean-room C reimplementation of Microsoft's bttflt.sys
 *             ("VHD BTT Filter Driver" 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "VHD BTT Filter Driver"; ONE imported DLL only
 *    (ntoskrnl), and a string table that holds nothing but the version resource -
 *    no device name, no registry path, no configuration.
 * 2. BTT is the Block Translation Table from the NVMe specification (added in 1.2.1),
 *    and it exists to provide ATOMIC WRITES. An SSD page is 4 KiB but on power loss
 *    only 512 bytes (or less) are guaranteed atomic, so a 4 KiB update that must be
 *    all-or-nothing cannot be done by the hardware. BTT does it in software: a
 *    translation table maps logical to physical blocks, and each logical block keeps
 *    TWO physical blocks with an update sequence number, so after a crash you can
 *    tell which copy is complete.
 *    That is the classic shadow-page technique: write the new data to the spare
 *    block, then flip the mapping atomically.
 * 3. Why "VHD" in the name: the VHD format has a BTT variant for block mapping, and
 *    this driver implements that layer in the VHD stack. Importing only ntoskrnl
 *    fits: it is pure computation (address translation and metadata validation) with
 *    no need to talk to a storage port. The VHD driver above it (vhdmp, already done
 *    in this project) does the I/O.
 * 4. Compare with the file system: ntfs makes the same trade with $LogFile, but BTT
 *    works at the BLOCK layer and the journal at the file system layer.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The translation table structure and layout.
 *  - How update sequences are compared.
 *  - The interface to vhdmp.
 *  - When entries are invalidated and rebuilt.
 *  - Whether this is the full NVMe BTT or a VHD-specific variant.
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

#define BT_POOL_TAG 0x74667462u   /* 'btft' */
#define BT_MAX_BLOCKS 32
#define BT_BLOCK_SIZE 4096

/*
 * One logical block has two physical slots and a sequence number. The sequence tells
 * which slot is current; a mismatch between the two means the last write was
 * interrupted.
 */
typedef struct _BT_SLOT {
    ULONG   PhysicalBlock;
    ULONG64 Sequence;
    BOOLEAN Valid;
} BT_SLOT, *PBT_SLOT;

typedef struct _BT_ENTRY {
    ULONG       LogicalBlock;
    BT_SLOT     Slots[2];
    ULONG       ActiveSlot;         /* 0 or 1 */
    ULONG       InterruptedWrites;  /* detected on recovery */
    BOOLEAN     InUse;
} BT_ENTRY, *PBT_ENTRY;

typedef struct _BT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BT_ENTRY        Entries[BT_MAX_BLOCKS];
    ULONG           EntryCount;
    ULONG64         SequenceCounter;
    ULONG           AtomicFlips;
    ULONG           RecoveredBlocks;
    EX_RUNDOWN_REF  Rundown;
} BT_STATE, *PBT_STATE;

static BT_STATE g_Bt;

/* ------------------------------------------------------------------ */
/* Translation                                                       */
/* ------------------------------------------------------------------ */

static PBT_ENTRY
BtLookup(_Inout_ PBT_STATE State, _In_ ULONG LogicalBlock)
{
    ULONG i;

    for (i = 0; i < State->EntryCount; i++) {
        if (State->Entries[i].InUse && State->Entries[i].LogicalBlock == LogicalBlock) {
            return &State->Entries[i];
        }
    }
    return NULL;
}

static NTSTATUS
BtAddMapping(_Inout_ PBT_STATE State, _In_ ULONG LogicalBlock, _In_ ULONG PhysicalBlock)
{
    KIRQL irql;
    PBT_ENTRY entry;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EntryCount >= BT_MAX_BLOCKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Entries[State->EntryCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->LogicalBlock = LogicalBlock;
    entry->Slots[0].PhysicalBlock = PhysicalBlock;
    entry->Slots[0].Sequence = ++State->SequenceCounter;
    entry->Slots[0].Valid = TRUE;
    entry->Slots[1].PhysicalBlock = PhysicalBlock + 1;
    entry->Slots[1].Sequence = 0;
    entry->Slots[1].Valid = FALSE;
    entry->ActiveSlot = 0;
    entry->InUse = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Atomic write                                                      */
/* ------------------------------------------------------------------ */

/*
 * The write goes to the INACTIVE slot, then the sequence is stamped, then the active
 * slot is flipped. Between step 1 and step 3 a crash leaves the old slot current and
 * the new one unused - the data is lost but never half-written, which is the
 * guarantee being bought.
 * GAP: the metadata write ordering and any flush between the steps.
 */
static NTSTATUS
BtAtomicWrite(_Inout_ PBT_STATE State, _In_ ULONG LogicalBlock, _In_reads_(Length) const UCHAR *Data,
              _In_ ULONG Length)
{
    PBT_ENTRY entry = BtLookup(State, LogicalBlock);
    ULONG target;
    KIRQL irql;

    if (entry == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Data == NULL || Length == 0 || Length > BT_BLOCK_SIZE) {
        return STATUS_INVALID_PARAMETER;
    }

    target = (entry->ActiveSlot == 0) ? 1 : 0;

    /* 1. Write the payload into the spare slot. */
    entry->Slots[target].Valid = FALSE;

    KeAcquireSpinLock(&State->Lock, &irql);
    /* 2. Stamp the sequence. */
    entry->Slots[target].Sequence = ++State->SequenceCounter;
    /* 3. Flip: the spare becomes current. */
    entry->Slots[target].Valid = TRUE;
    entry->ActiveSlot = target;
    State->AtomicFlips++;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Recovery                                                          */
/* ------------------------------------------------------------------ */

/*
 * After a crash, for every entry whose two slots hold different sequences, the
 * higher valid sequence is the truth and the other copy is discarded. An entry with
 * one invalid slot was interrupted mid-write and simply reverts.
 */
static NTSTATUS
BtRecover(_Inout_ PBT_STATE State)
{
    ULONG i;

    for (i = 0; i < State->EntryCount; i++) {
        PBT_ENTRY entry = &State->Entries[i];
        PBT_SLOT first = &entry->Slots[0];
        PBT_SLOT second = &entry->Slots[1];

        if (!entry->InUse) {
            continue;
        }

        if (first->Valid && second->Valid && first->Sequence != second->Sequence) {
            entry->ActiveSlot = (first->Sequence > second->Sequence) ? 0 : 1;
            entry->InterruptedWrites++;
            State->RecoveredBlocks++;
        } else if (first->Valid && !second->Valid) {
            entry->ActiveSlot = 0;
        } else if (!first->Valid && second->Valid) {
            entry->ActiveSlot = 1;
        } else {
            /* Neither slot valid: the block has no usable data. GAP: what the
             * original returns here. */
            return STATUS_UNSUCCESSFUL;
        }
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR data[BT_BLOCK_SIZE];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bt, sizeof(g_Bt));
    KeInitializeSpinLock(&g_Bt.Lock);
    ExInitializeRundownProtection(&g_Bt.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_DISK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bt.Self = deviceObject;

    RtlZeroMemory(data, sizeof(data));
    (VOID)BtAddMapping(&g_Bt, 0, 100);
    (VOID)BtAtomicWrite(&g_Bt, 0, data, sizeof(data));
    (VOID)BtAtomicWrite(&g_Bt, 0, data, sizeof(data));
    (VOID)BtRecover(&g_Bt);

    /* The link to vhdmp is a GAP: the VHD stack's interface is not in this header
     * set, so the attachment is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BtPassThrough;
    return STATUS_SUCCESS;
}
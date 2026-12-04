/*
 * null.c — Clean-room C reimplementation of Microsoft's Null.sys
 *          (x64, analyzed from Windows 11 24H2/25H2 shipping binary)
 *
 * Methodology: black-box static analysis (objdump disassembly, imports,
 * strings) plus live verification of the device security descriptor via
 * GetSecurityInfo on \\.\NUL. No Microsoft source/decompiler output used.
 * Evidence trail: ../../analysis/null_analysis.md
 *
 * Observed behavior contract:
 *  - Creates \Device\Null, FILE_DEVICE_NULL (0x15), FILE_DEVICE_SECURE_OPEN,
 *    extension = one FAST_IO_DISPATCH (0xE0 bytes on Win11). Device flags left
 *    at 0 (no buffered/direct I/O — reads return EOF, writes discard without
 *    touching any buffer).
 *  - Device SD (verified on live system):
 *      O:BA G:SY D:(A;;0x1201BF;;;WD)(A;;FA;;;SY)(A;;FA;;;BA)
 *           (A;;0x1200A9;;;RC)(A;;0x1201BF;;;AC)(A;;0x1201BF;;;S-1-15-2-2)
 *      SACL: one mandatory-integrity-label ACE (label SID from SeExports).
 *  - IRP_MJ_CREATE/CLOSE: SUCCESS; marks synchronous file objects
 *    (FileObject->PrivateCacheMap = 1 — observed quirk).
 *  - IRP_MJ_READ:  STATUS_END_OF_FILE, 0 bytes.
 *  - IRP_MJ_WRITE: STATUS_SUCCESS, Information = requested length (discard).
 *  - IRP_MJ_QUERY_INFORMATION: only FileStandardInformation (class 5) —
 *    returns {0, 0, NumberOfLinks=1, FALSE, FALSE}; other classes:
 *    STATUS_INVALID_INFO_CLASS with Information = requested length.
 *  - IRP_MJ_LOCK_CONTROL: SUCCESS.
 *  - All other majors: completed with the status already present in the IRP.
 *  - FastIoRead/FastIoWrite registered (same EOF / full-length semantics).
 *  - MmPageEntireDriver() is called in DriverEntry (original is pageable).
 *
 * Deliberately omitted: the "Wil" feature-staging/telemetry machinery
 * (RtlRegisterFeatureUsageProvider etc., the fothk section). It is build
 * instrumentation, not driver behavior. The original gates the SD application
 * behind one such feature flag; current builds have it enabled, so the SD is
 * applied unconditionally here.
 */

#include <ddk/ntddk.h>

#ifndef FILE_DEVICE_NULL
#define FILE_DEVICE_NULL 0x00000015
#endif
#ifndef STATUS_END_OF_FILE
#define STATUS_END_OF_FILE ((NTSTATUS)0xC0000011L)
#endif
#ifndef STATUS_INVALID_INFO_CLASS
#define STATUS_INVALID_INFO_CLASS ((NTSTATUS)0xC0000003L)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif
#ifndef ACE_REVISION
#define ACE_REVISION 2
#endif

/* sizeof(SECURITY_DESCRIPTOR) is 0x28; kernel headers ship it opaque. */
typedef struct _NULL_SD { ULONG_PTR Opaque[5]; } NULL_SD;

/*
 * MinGW's ddk headers name the IO_STACK_LOCATION member "QueryFile" where the
 * WDK names it "QueryInformation" (identical layout).
 */
#define QueryInformation QueryFile

/* Access masks observed in the binary */
#define NULL_MASK_RW  0x001201BFu   /* generic read|write|execute minus FILE_DELETE_CHILD */
#define NULL_MASK_RX  0x001200A9u   /* generic read|execute */

/* Pool tags observed in the binary */
#define NULL_TAG_DACL 0x44736C4Eu   /* "NlsD" */
#define NULL_TAG_SACL 0x53736C4Eu   /* "NlsS" */

/*
 * View of ntoskrnl's SEP_EXPORTS covering exactly the members the original
 * driver dereferences (offsets verified against the binary; SID identities
 * verified against the live SDDL of \Device\Null).
 */
typedef struct _SEP_EXPORTS_VIEW {
    UCHAR _pad000[0x0C0];
    PSID  SeWorldSid;                     /* +0x0C0  WD  — 0x1201BF */
    UCHAR _pad0C8[0x108 - 0x0C8];
    PSID  SeLocalSystemSid;               /* +0x108  SY  — FULL, device group */
    PSID  SeAliasAdminsSid;               /* +0x110  BA  — FULL, device owner */
    UCHAR _pad118[0x158 - 0x118];
    PSID  SeRestrictedSid;                /* +0x158  RC  — 0x1200A9 */
    UCHAR _pad160[0x1E0 - 0x160];
    PSID  SeSystemMandatoryLabelSid;      /* +0x1E0      — SACL integrity label */
    UCHAR _pad1E8[0x208 - 0x1E8];
    PSID  SeAllAppPackagesSid;            /* +0x208  AC  — 0x1201BF */
    UCHAR _pad210[0x258 - 0x210];
    PSID  SeAllRestrictedAppPackagesSid;  /* +0x258  S-1-15-2-2 — 0x1201BF */
} SEP_EXPORTS_VIEW;

extern SEP_EXPORTS_VIEW *SeExports;   /* ntoskrnl data export */

/* Missing from some WDM header sets (all documented by Microsoft). */
NTKERNELAPI NTSTATUS RtlCreateSecurityDescriptor(PSECURITY_DESCRIPTOR, ULONG);
NTKERNELAPI NTSTATUS RtlSetOwnerSecurityDescriptor(PSECURITY_DESCRIPTOR, PSID, BOOLEAN);
NTKERNELAPI NTSTATUS RtlSetGroupSecurityDescriptor(PSECURITY_DESCRIPTOR, PSID, BOOLEAN);
NTKERNELAPI NTSTATUS RtlSetDaclSecurityDescriptor(PSECURITY_DESCRIPTOR, BOOLEAN, PACL, BOOLEAN);
NTKERNELAPI NTSTATUS RtlSetSaclSecurityDescriptor(PSECURITY_DESCRIPTOR, BOOLEAN, PACL, BOOLEAN);
NTKERNELAPI NTSTATUS RtlCreateAcl(PACL, ULONG, ULONG);
NTKERNELAPI NTSTATUS RtlAddAccessAllowedAce(PACL, ULONG, ACCESS_MASK, PSID);
NTKERNELAPI NTSTATUS RtlAddMandatoryAce(PACL, ULONG, ULONG, PSID, ULONG, ULONG);
NTKERNELAPI ULONG    RtlLengthSid(PSID);
NTKERNELAPI NTSTATUS ObSetSecurityObjectByPointer(PVOID, ULONG, PSECURITY_DESCRIPTOR);
NTKERNELAPI PVOID    ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI VOID     ExFreePoolWithTag(PVOID, ULONG);

static NTSTATUS
NullComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* ------------------------------------------------------------------ */
/* IRP dispatch (single routine for every registered major function)   */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NullDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    UNREFERENCED_PARAMETER(DeviceObject);

    switch (sp->MajorFunction) {
    case IRP_MJ_CREATE:
    case IRP_MJ_CLOSE:
        /* Observed quirk: synchronous file objects get PrivateCacheMap=1. */
        if (sp->FileObject->Flags & FO_SYNCHRONOUS_IO) {
            sp->FileObject->PrivateCacheMap = (PVOID)1;
        }
        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        break;

    case IRP_MJ_READ:
        status = STATUS_END_OF_FILE;
        Irp->IoStatus.Information = 0;
        break;

    case IRP_MJ_WRITE:
        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sp->Parameters.Write.Length;
        break;

    case IRP_MJ_QUERY_INFORMATION:
        if (sp->Parameters.QueryInformation.FileInformationClass == FileStandardInformation) {
            PFILE_STANDARD_INFORMATION info =
                (PFILE_STANDARD_INFORMATION)Irp->AssociatedIrp.SystemBuffer;
            info->AllocationSize.QuadPart = 0;
            info->EndOfFile.QuadPart = 0;
            info->NumberOfLinks = 1;
            info->DeletePending = FALSE;
            info->Directory = FALSE;
            status = STATUS_SUCCESS;
            Irp->IoStatus.Information = sizeof(FILE_STANDARD_INFORMATION);
        } else {
            status = STATUS_INVALID_INFO_CLASS;
            Irp->IoStatus.Information = sp->Parameters.QueryInformation.Length;
        }
        break;

    case IRP_MJ_LOCK_CONTROL:
        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        break;

    default:
        /* Original completes the IRP with the status already in it. */
        status = Irp->IoStatus.Status;
        break;
    }

    return NullComplete(Irp, status, Irp->IoStatus.Information);
}

/* ------------------------------------------------------------------ */
/* Fast I/O                                                            */
/* ------------------------------------------------------------------ */

static BOOLEAN NTAPI
NullFastIoRead(_In_ PFILE_OBJECT FileObject, _In_ PLARGE_INTEGER FileOffset,
               _In_ ULONG Length, _In_ BOOLEAN Wait, _In_ ULONG LockKey,
               _In_ PVOID Buffer, _Out_ PIO_STATUS_BLOCK IoStatus, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(FileObject);
    UNREFERENCED_PARAMETER(FileOffset);
    UNREFERENCED_PARAMETER(Length);
    UNREFERENCED_PARAMETER(Wait);
    UNREFERENCED_PARAMETER(LockKey);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Irp);

    IoStatus->Status = STATUS_END_OF_FILE;
    IoStatus->Information = 0;
    return TRUE;
}

static BOOLEAN NTAPI
NullFastIoWrite(_In_ PFILE_OBJECT FileObject, _In_ PLARGE_INTEGER FileOffset,
                _In_ ULONG Length, _In_ BOOLEAN Wait, _In_ ULONG LockKey,
                _In_ PVOID Buffer, _Out_ PIO_STATUS_BLOCK IoStatus, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(FileObject);
    UNREFERENCED_PARAMETER(FileOffset);
    UNREFERENCED_PARAMETER(Wait);
    UNREFERENCED_PARAMETER(LockKey);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Irp);

    IoStatus->Status = STATUS_SUCCESS;
    IoStatus->Information = Length;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Security descriptor (SIDs taken from SeExports, as the original does) */
/* ------------------------------------------------------------------ */

static NTSTATUS
NullApplySecurity(_In_ PDEVICE_OBJECT DeviceObject)
{
    NULL_SD sd;
    PACL dacl = NULL;
    PACL sacl = NULL;
    ULONG size;
    NTSTATUS status;

    RtlCreateSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    RtlSetOwnerSecurityDescriptor(&sd, SeExports->SeAliasAdminsSid, FALSE);
    RtlSetGroupSecurityDescriptor(&sd, SeExports->SeLocalSystemSid, FALSE);

    /* DACL: 6 access-allowed ACEs (size constant 0x38 observed in binary) */
    size = RtlLengthSid(SeExports->SeAllRestrictedAppPackagesSid)
         + RtlLengthSid(SeExports->SeAllAppPackagesSid)
         + RtlLengthSid(SeExports->SeRestrictedSid)
         + RtlLengthSid(SeExports->SeAliasAdminsSid)
         + RtlLengthSid(SeExports->SeLocalSystemSid)
         + RtlLengthSid(SeExports->SeWorldSid)
         + 0x38;

    dacl = (PACL)ExAllocatePool2(POOL_FLAG_PAGED, size, NULL_TAG_DACL);
    if (dacl == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = RtlCreateAcl(dacl, size, ACL_REVISION);
    if (!NT_SUCCESS(status)) goto Cleanup;
    status = RtlAddAccessAllowedAce(dacl, ACE_REVISION, NULL_MASK_RW, SeExports->SeWorldSid);
    if (!NT_SUCCESS(status)) goto Cleanup;
    status = RtlAddAccessAllowedAce(dacl, ACE_REVISION, FILE_ALL_ACCESS, SeExports->SeLocalSystemSid);
    if (!NT_SUCCESS(status)) goto Cleanup;
    status = RtlAddAccessAllowedAce(dacl, ACE_REVISION, FILE_ALL_ACCESS, SeExports->SeAliasAdminsSid);
    if (!NT_SUCCESS(status)) goto Cleanup;
    status = RtlAddAccessAllowedAce(dacl, ACE_REVISION, NULL_MASK_RX, SeExports->SeRestrictedSid);
    if (!NT_SUCCESS(status)) goto Cleanup;
    status = RtlAddAccessAllowedAce(dacl, ACE_REVISION, NULL_MASK_RW, SeExports->SeAllAppPackagesSid);
    if (!NT_SUCCESS(status)) goto Cleanup;
    status = RtlAddAccessAllowedAce(dacl, ACE_REVISION, NULL_MASK_RW, SeExports->SeAllRestrictedAppPackagesSid);
    if (!NT_SUCCESS(status)) goto Cleanup;
    status = RtlSetDaclSecurityDescriptor(&sd, TRUE, dacl, FALSE);
    if (!NT_SUCCESS(status)) goto Cleanup;

    /* SACL: single mandatory integrity label ACE */
    size = RtlLengthSid(SeExports->SeSystemMandatoryLabelSid) + 0x10;
    sacl = (PACL)ExAllocatePool2(POOL_FLAG_PAGED, size, NULL_TAG_SACL);
    if (sacl == NULL) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    status = RtlCreateAcl(sacl, size, ACL_REVISION);
    if (!NT_SUCCESS(status)) goto Cleanup;
    /* Policy 0x11 / mask 1 are the exact immediates found in the binary. */
    status = RtlAddMandatoryAce(sacl, ACE_REVISION, 0,
                                SeExports->SeSystemMandatoryLabelSid, 0x11, 1);
    if (!NT_SUCCESS(status)) goto Cleanup;
    status = RtlSetSaclSecurityDescriptor(&sd, TRUE, sacl, FALSE);
    if (!NT_SUCCESS(status)) goto Cleanup;

    status = ObSetSecurityObjectByPointer(DeviceObject,
                                          OWNER_SECURITY_INFORMATION |
                                          GROUP_SECURITY_INFORMATION |
                                          DACL_SECURITY_INFORMATION |
                                          SACL_SECURITY_INFORMATION,
                                          &sd);
Cleanup:
    ExFreePoolWithTag(dacl, NULL_TAG_DACL);
    if (sacl != NULL) {
        ExFreePoolWithTag(sacl, NULL_TAG_SACL);
    }
    return status;
}

/* ------------------------------------------------------------------ */

static VOID NTAPI
NullUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    /* Original walks the device chain, deleting every device. */
    while (DriverObject->DeviceObject != NULL) {
        IoDeleteDevice(DriverObject->DeviceObject);
    }
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING deviceName;
    PDEVICE_OBJECT dev = NULL;
    PFAST_IO_DISPATCH fastIo;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    /* As observed: the original makes itself fully pageable. */
    MmPageEntireDriver((PVOID)(ULONG_PTR)&DriverEntry);

    RtlInitUnicodeString(&deviceName, L"\\Device\\Null");

    /* Extension is exactly one FAST_IO_DISPATCH (0xE0 on Win11 24H2). */
    status = IoCreateDevice(DriverObject,
                            sizeof(FAST_IO_DISPATCH),
                            &deviceName,
                            FILE_DEVICE_NULL,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* NOTE: original does NOT set DO_BUFFERED_IO/DO_DIRECT_IO. */

    /* Original gates this behind a feature-staging flag (enabled on current
     * builds — verified via the live SDDL); applied unconditionally here. */
    status = NullApplySecurity(dev);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(dev);
        return status;
    }

    DriverObject->DriverUnload = NullUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = NullDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NullDispatch;
    DriverObject->MajorFunction[IRP_MJ_READ] = NullDispatch;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = NullDispatch;
    DriverObject->MajorFunction[IRP_MJ_QUERY_INFORMATION] = NullDispatch;
    DriverObject->MajorFunction[IRP_MJ_LOCK_CONTROL] = NullDispatch;

    fastIo = (PFAST_IO_DISPATCH)dev->DeviceExtension;
    RtlZeroMemory(fastIo, sizeof(*fastIo));
    fastIo->SizeOfFastIoDispatch = sizeof(*fastIo);
    /* MinGW's FAST_IO_READ/WRITE prototypes end in PDEVICE_OBJECT where the
     * modern WDK ends in PIRP (same register); cast to compile against both. */
    fastIo->FastIoRead = (PFAST_IO_READ)NullFastIoRead;
    fastIo->FastIoWrite = (PFAST_IO_WRITE)NullFastIoWrite;
    DriverObject->FastIoDispatch = fastIo;

    return STATUS_SUCCESS;
}

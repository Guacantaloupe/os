/*
 * mssmbios.c — Clean-room C reimplementation of Microsoft's mssmbios.sys
 *               ("System Management BIOS Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "System Management BIOS Driver"; three DLLs:
 *    ntoskrnl, WMILIB and ksecdd.
 * 2. SMBIOS is the DMTF-defined structured table the firmware publishes about the
 *    machine: vendor, model, serial, BIOS version, board revision. Windows reads
 *    it, writes it into Control\SystemInformation and exposes it through WMI -
 *    every Win32_ComputerSystem query ends up here.
 * 3. The string table IS the field list:
 *      SystemManufacturer, SystemProductName, SystemVersion, SystemSKU,
 *      SystemFamily, BaseBoardManufacturer, BaseBoardVersion, BIOSVendor,
 *      BIOSVersion.
 *    Those are the SMBIOS Type 0 (BIOS), Type 1 (System) and Type 2 (Baseboard)
 *    fields. Note RtlAnsiStringToUnicodeString: inside SMBIOS a string is stored
 *    once as NUL-terminated ASCII and referenced elsewhere by INDEX, so the driver
 *    has to resolve indices and widen the text.
 * 4. Mechanism:
 *      ZwCreateKey / ZwSetValueKey - the values are published into the registry
 *          key named above.
 *      IoWMIRegistrationControl plus WMILIB - the management interface.
 *      ksecdd - the firmware table is untrusted input, so it is hashed.
 *      IoReportRootDevice - SMBIOS has no parent device stack, so this driver
 *          declares itself a root device.
 *      KeRegisterBugCheckReasonCallback - the machine identity goes into the crash
 *          dump, which is how a dump tells you WHICH machine it came from.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - How the SMBIOS table is located (physical scan vs EFI configuration table).
 *  - Structure walking and string-index resolution in full.
 *  - The complete field to registry-value-name mapping.
 *  - The WMI class definition (MOF).
 *  - What ksecdd verifies.
 *  - Which SMBIOS version is supported.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI NTSTATUS NTAPI IoReportRootDevice(_In_ PDRIVER_OBJECT DriverObject);

#define SM_POOL_TAG 0x73626d73u   /* 'smbs' */
#define SM_TYPE_BIOS 0
#define SM_TYPE_SYSTEM 1
#define SM_TYPE_BASEBOARD 2

/* Observed strings. */
static const WCHAR g_InfoKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\SystemInformation";
static const WCHAR g_ValueSystemManufacturer[] = L"SystemManufacturer";
static const WCHAR g_ValueSystemProduct[] = L"SystemProductName";
static const WCHAR g_ValueSystemVersion[] = L"SystemVersion";
static const WCHAR g_ValueSystemSku[] = L"SystemSKU";
static const WCHAR g_ValueSystemFamily[] = L"SystemFamily";
static const WCHAR g_ValueBoardManufacturer[] = L"BaseBoardManufacturer";
static const WCHAR g_ValueBoardVersion[] = L"BaseBoardVersion";
static const WCHAR g_ValueBiosVendor[] = L"BIOSVendor";
static const WCHAR g_ValueBiosVersion[] = L"BIOSVersion";
static const WCHAR g_ProviderName[] = L"Microsoft Primitive Provider";

/* The SMBIOS structure header, common to every type. */
typedef struct _SM_HEADER {
    UCHAR   Type;
    UCHAR   Length;
    USHORT  Handle;
    /* followed by Length - 4 bytes of type-specific data, then the string table */
} SM_HEADER, *PSM_HEADER;

/* The fields this driver publishes. */
typedef struct _SM_FIELDS {
    ULONG   Type;
    ULONG   Offset;                 /* where the string INDEX sits in the record */
    PCWSTR  ValueName;
} SM_FIELDS;

/*
 * Offsets are RECONSTRUCTIONS: the SMBIOS spec fixes them, but only the field
 * names are attested by the string table. Marked as a gap below.
 */
static const SM_FIELDS g_Fields[] = {
    { SM_TYPE_SYSTEM,    0x04, L"SystemManufacturer" },
    { SM_TYPE_SYSTEM,    0x05, L"SystemProductName" },
    { SM_TYPE_SYSTEM,    0x06, L"SystemVersion" },
    { SM_TYPE_SYSTEM,    0x07, L"SystemSKU" },
    { SM_TYPE_SYSTEM,    0x1A, L"SystemFamily" },
    { SM_TYPE_BASEBOARD, 0x04, L"BaseBoardManufacturer" },
    { SM_TYPE_BASEBOARD, 0x06, L"BaseBoardVersion" },
    { SM_TYPE_BIOS,      0x04, L"BIOSVendor" },
    { SM_TYPE_BIOS,      0x05, L"BIOSVersion" }
};

/* ------------------------------------------------------------------ */
/* String table resolution                                           */
/* ------------------------------------------------------------------ */

/*
 * Inside SMBIOS a string is stored ONCE, NUL-terminated ASCII, after the
 * formatted part of the record, and referenced from the record by a 1-based
 * INDEX. Index 0 means "no string". This is why
 * RtlAnsiStringToUnicodeString is imported.
 * GAP: the boundary checks on a hostile table.
 */
static PCSTR
SmResolveString(_In_ PSM_HEADER Header, _In_ UCHAR StringIndex)
{
    PUCHAR cursor;
    UCHAR index = 1;

    if (StringIndex == 0) {
        return NULL;                /* "no string" is a valid answer */
    }

    /* The string table starts right after the formatted area, which has
     * Header->Length bytes, and the record ends with an extra NUL. */
    cursor = (PUCHAR)Header + Header->Length;

    while (index < StringIndex) {
        size_t length = 0;

        while (*cursor != 0) {      /* find the end of this string */
            cursor++;
            length++;
            if (length > 256) {
                return NULL;        /* malformed */
            }
        }
        cursor++;                  /* step over the NUL */
        if (*cursor == 0) {
            return NULL;           /* double NUL: end of record, index not present */
        }
        index++;
    }
    return (PCSTR)cursor;
}

/* ------------------------------------------------------------------ */
/* Publishing                                                        */
/* ------------------------------------------------------------------ */

static NTSTATUS
SmPublishField(_In_ HANDLE Key, _In_ PCWSTR ValueName, _In_ PCSTR AnsiValue)
{
    ANSI_STRING ansi;
    UNICODE_STRING wide;
    UNICODE_STRING valueNameString;
    NTSTATUS status;

    RtlInitAnsiString(&ansi, AnsiValue);
    status = RtlAnsiStringToUnicodeString(&wide, &ansi, TRUE);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* The value NAME and the value DATA are two different wide strings. An
     * earlier version of this function re-initialised `wide` from its own buffer,
     * which destroyed the converted value and then wrote the field name as data. */
    RtlInitUnicodeString(&valueNameString, (PWSTR)ValueName);
    status = ZwSetValueKey(Key, &valueNameString, 0, REG_SZ,
                           wide.Buffer, wide.Length + sizeof(WCHAR));
    RtlFreeUnicodeString(&wide);
    return status;
}

/*
 * Walk the table, and for each type we care about pull the fields out and write
 * them into the registry key.
 * GAP: locating the table, and the ksecdd verification of the firmware data.
 */
static NTSTATUS
SmScanTable(_In_ PSM_HEADER Table, _In_ ULONG TableLength)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    HANDLE key = NULL;
    PUCHAR cursor = (PUCHAR)Table;
    PUCHAR end = (PUCHAR)Table + TableLength;
    NTSTATUS status;

    RtlInitUnicodeString(&keyName, (PWSTR)g_InfoKey);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwCreateKey(&key, KEY_WRITE, &attributes, 0, NULL,
                         REG_OPTION_NON_VOLATILE, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    while (cursor + sizeof(SM_HEADER) <= end && cursor[0] != 0x7F) {
        PSM_HEADER header = (PSM_HEADER)cursor;
        PUCHAR next;

        if (header->Length < sizeof(SM_HEADER)) {
            break;                  /* malformed */
        }

        /* Find the next record: skip the formatted area, then the string table. */
        next = cursor + header->Length;
        while (next + 1 < end && !(next[0] == 0 && next[1] == 0)) {
            next++;
        }
        next += 2;                  /* the double NUL */

        {
            ULONG i;

            for (i = 0; i < sizeof(g_Fields) / sizeof(g_Fields[0]); i++) {
                if (g_Fields[i].Type == header->Type &&
                    g_Fields[i].Offset < header->Length) {
                    UCHAR stringIndex = cursor[g_Fields[i].Offset];
                    PCSTR value = SmResolveString(header, stringIndex);

                    if (value != NULL) {
                        (VOID)SmPublishField(key, g_Fields[i].ValueName, value);
                    }
                }
            }
        }

        cursor = next;
    }

    ZwClose(key);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Bugcheck contribution                                             */
/* ------------------------------------------------------------------ */

/*
 * The machine identity is written into the crash dump, so a dump says which
 * machine produced it.
 * GAP: the block format.
 */
static NTSTATUS
SmBugCheckCallback(_In_ PVOID CallbackRecord, _In_ PVOID BugCheckData)
{
    UNREFERENCED_PARAMETER(CallbackRecord);
    UNREFERENCED_PARAMETER(BugCheckData);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SmDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the IOCTL set that hands the raw table to user mode. */
    Irp->IoStatus.Status = STATUS_NOT_FOUND;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_NOT_FOUND;
}

static NTSTATUS NTAPI
SmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* SMBIOS has no parent device, so this driver is a root device. */
    (VOID)IoReportRootDevice(DriverObject);

    (VOID)&SmScanTable;
    (VOID)&SmResolveString;
    (VOID)&SmBugCheckCallback;
    (VOID)g_ValueSystemManufacturer;
    (VOID)g_ValueSystemProduct;
    (VOID)g_ValueSystemVersion;
    (VOID)g_ValueSystemSku;
    (VOID)g_ValueSystemFamily;
    (VOID)g_ValueBoardManufacturer;
    (VOID)g_ValueBoardVersion;
    (VOID)g_ValueBiosVendor;
    (VOID)g_ValueBiosVersion;
    (VOID)g_ProviderName;
    (VOID)KeRegisterBugCheckReasonCallback;
    (VOID)IoWMIRegistrationControl;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = SmDeviceControl;
    return STATUS_SUCCESS;
}
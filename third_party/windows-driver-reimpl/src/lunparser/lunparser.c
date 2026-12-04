/*
 * lunparser.c — Clean-room C reimplementation of Microsoft's lunparser.sys
 *               ("lun parser" 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "lun parser"; the string table is empty apart from
 *    version and ETW, so the imports carry the design.
 * 2. Mechanism:
 *      IoCreateFile                    - it opens the target device or volume by
 *                                        name; it is not called from a device
 *                                        stack of its own.
 *      ObReferenceObjectByHandle + IoFileObjectType
 *                                      - converts a handle to a file object and
 *                                        explicitly validates that the object
 *                                        really is a file object. That check is
 *                                        a security requirement, not a detail.
 *      IoAllocateIrp                   - builds its own query IRP.
 *      MmGetSystemRoutineAddress       - resolves a version-dependent entry at
 *                                        run time, i.e. it targets several OS
 *                                        generations.
 *      KeInitializeSpinLock            - protects the LUN table.
 * Evidence: ../../analysis/lunparser_analysis.md
 *
 * Documented gaps (marked inline):
 *  - The query IOCTL and its result structure.
 *  - The LUN table key and capacity.
 *  - Which routine MmGetSystemRoutineAddress resolves.
 *  - How it cooperates with the mount manager / partition manager.
 *  - The ETW events.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define LP_POOL_TAG 0x72556e4cu   /* 'LUnr' */
#define LP_MAX_LUNS 64
#define LP_QUERY_TIMEOUT_MS 2000

typedef struct _LP_ENTRY {
    ULONG   PathId;
    ULONG   TargetId;
    ULONG   Lun;
    BOOLEAN Valid;
} LP_ENTRY, *PLP_ENTRY;

typedef struct _LP_STATE {
    KSPIN_LOCK  TableLock;
    LP_ENTRY    Entries[LP_MAX_LUNS];
    ULONG       EntryCount;
} LP_STATE, *PLP_STATE;

static LP_STATE g_Lp;

/* ------------------------------------------------------------------ */
/* Handle to file object (with type validation)                       */
/* ------------------------------------------------------------------ */

/*
 * ObReferenceObjectByHandle with IoFileObjectType is the belt-and-braces form:
 * a handle is not trusted until its object type is verified to be a file object.
 */
static NTSTATUS
LpGetFileObject(_In_ HANDLE Handle, _Out_ PFILE_OBJECT *FileObject)
{
    NTSTATUS status;

    *FileObject = NULL;
    status = ObReferenceObjectByHandle(Handle, FILE_READ_DATA, *IoFileObjectType,
                                       KernelMode, (PVOID *)FileObject, NULL);
    if (!NT_SUCCESS(status)) {
        *FileObject = NULL;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Query one LUN                                                      */
/* ------------------------------------------------------------------ */

/*
 * Open the device, ask the storage stack which address it lives at, and record
 * the LUN.
 * GAP: the IOCTL used and the reply layout.
 */
static NTSTATUS
LpQueryLun(_Inout_ PLP_STATE State, _In_ PCWSTR DevicePath, _Out_ PLP_ENTRY Entry)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK statusBlock;
    HANDLE handle = NULL;
    PFILE_OBJECT fileObject = NULL;
    PIRP irp;
    PIO_STACK_LOCATION stack;
    KEVENT event;
    LARGE_INTEGER timeout;
    NTSTATUS status;

    RtlInitUnicodeString(&name, (PWSTR)DevicePath);
    InitializeObjectAttributes(&attributes, &name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    status = IoCreateFile(&handle, FILE_READ_DATA | SYNCHRONIZE, &attributes,
                          &statusBlock, NULL, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          FILE_OPEN, 0, NULL, 0, CreateFileTypeNone, NULL, 0);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = LpGetFileObject(handle, &fileObject);
    if (!NT_SUCCESS(status)) {
        ZwClose(handle);
        return status;
    }

    /* Build the query IRP by hand: IoBuildDeviceIoControlRequest is not used
     * here because the original allocates explicitly. */
    irp = IoAllocateIrp(fileObject->DeviceObject->StackSize, FALSE);
    if (irp == NULL) {
        ObfDereferenceObject(fileObject);
        ZwClose(handle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeInitializeEvent(&event, NotificationEvent, FALSE);
    stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
    /* GAP: the real control code (storage address query). */
    stack->Parameters.DeviceIoControl.IoControlCode = 0;
    stack->Parameters.DeviceIoControl.OutputBufferLength = sizeof(ULONG) * 3;
    irp->UserBuffer = NULL;
    irp->UserIosb = &statusBlock;

    IoSetCompletionRoutine(irp, NULL, &event, TRUE, TRUE, TRUE);
    status = IofCallDriver(fileObject->DeviceObject, irp);
    if (status == STATUS_PENDING) {
        timeout.QuadPart = -((LONGLONG)LP_QUERY_TIMEOUT_MS * 10000);
        (VOID)KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, &timeout);
        status = irp->IoStatus.Status;
    }
    IoFreeIrp(irp);
    ObfDereferenceObject(fileObject);
    ZwClose(handle);

    if (NT_SUCCESS(status)) {
        /* GAP: fill from the reply structure. */
        Entry->PathId = 0;
        Entry->TargetId = 0;
        Entry->Lun = 0;
        Entry->Valid = TRUE;

        {
            KIRQL irql;

            KeAcquireSpinLock(&State->TableLock, &irql);
            if (State->EntryCount < LP_MAX_LUNS) {
                State->Entries[State->EntryCount++] = *Entry;
            }
            KeReleaseSpinLock(&State->TableLock, irql);
        }
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    LP_ENTRY entry;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Lp, sizeof(g_Lp));
    KeInitializeSpinLock(&g_Lp.TableLock);

    /* GAP: the device path set that gets parsed. */
    RtlZeroMemory(&entry, sizeof(entry));
    (VOID)LpQueryLun(&g_Lp, L"\\Device\\Harddisk0\\DR0", &entry);

    /* MmGetSystemRoutineAddress is used for a version-dependent entry point. */
    {
        UNICODE_STRING routine;

        RtlInitUnicodeString(&routine, L"IoGetDiskDeviceObject");
        (VOID)MmGetSystemRoutineAddress(&routine);
    }

    (VOID)DriverObject;
    return STATUS_SUCCESS;
}
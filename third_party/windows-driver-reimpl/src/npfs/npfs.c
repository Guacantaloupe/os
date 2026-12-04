/*
 * npfs.c — Clean-room C reimplementation of Microsoft's npfs.sys
 *              ("NPFS Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NPFS Driver"; one imported DLL only: ntoskrnl, 110 functions; no INF exists (inbox, service group "File system"). The binary is string-poor:
 *    it carries no human-readable error text, only status codes, which is what a
 *    namespace driver looks like.
 * 2. Mechanism:
 *      \Device\NamedPipe - the single device object the whole namespace hangs off.
 *      RtlInitializeUnicodePrefix / RtlInsertUnicodePrefix / RtlFindUnicodePrefix
 *          / RtlRemoveUnicodePrefix with RtlUpcaseUnicodeString
 *          - a case-insensitive Unicode prefix table. This is how a name is
 *          resolved: uppercase it, then look it up. FsRtlIsNameInExpression
 *          handles the wildcard forms.
 *      the manual descriptor set (RtlCreateSecurityDescriptor, RtlCreateAcl,
 *          RtlAddAccessAllowedAce, RtlSetOwnerSecurityDescriptor,
 *          RtlAbsoluteToSelfRelativeSD, RtlLengthSid) plus SeAccessCheck,
 *          SeAssignSecurity, SeQueryInformationToken, SeOpenObjectAuditAlarm and
 *          the impersonation group (SeCreateClientSecurity,
 *          SeImpersonateClientEx, SeDeleteClientSecurity)
 *          - a named pipe carries a security descriptor, and the server side is
 *          checked with the CLIENT's token, not the caller's.
 *      PsCreateSiloContext / PsInsertPermanentSiloContext / PsAttachSiloToCurrentThread
 *          - one namespace PER CONTAINER, which is why the silo family is here.
 *      Ex*PushLock* / KeEnterCriticalRegion - the namespace lock.
 * 3. Skeleton-level: the whole .text is tiny (the working set lives in the
 *    paginated section), so the skeleton is a fair share of the real thing.
 *
 * Documented gaps (marked inline):
 *  - The object header layout for a named pipe.
 *  - The read/write state machine (messages/pipe buffering).
 *  - The impersonation decision points.
 *  - AppContainer path composition (Sessions\\\\%ld\\\\AppContainerNamedObjects) and the CompatFlags behaviour.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_OBJECT_NAME_NOT_FOUND
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034L)
#endif
#ifndef STATUS_OBJECT_NAME_COLLISION
#define STATUS_OBJECT_NAME_COLLISION ((NTSTATUS)0xC0000035L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI BOOLEAN NTAPI FsRtlIsNameInExpression(_In_ PUNICODE_STRING Expression,
                                                     _In_ PUNICODE_STRING Name,
                                                     _In_ BOOLEAN IgnoreCase,
                                                     _In_opt_ PWCHAR UpcaseTable);
NTKERNELAPI NTSTATUS NTAPI SeQueryInformationToken(_In_ PVOID Token,
                                                     _In_ ULONG TokenInformationClass,
                                                     _Out_ PVOID *TokenInformation);
NTKERNELAPI NTSTATUS NTAPI SeCreateClientSecurity(_In_ PVOID ClientToken,
                                                     _In_ PVOID ClientSecurityQos,
                                                     _In_ BOOLEAN RemoteSession,
                                                     _Out_ PVOID ClientContext);
NTKERNELAPI VOID NTAPI SeImpersonateClientEx(_In_ PVOID ClientContext, _In_opt_ PVOID ServerThread);
NTKERNELAPI NTSTATUS NTAPI PsCreateSiloContext(_In_ PVOID Silo, _In_ ULONG Size,
                                              _In_opt_ PVOID Cleanup, _Out_ PVOID *Context);
NTKERNELAPI NTSTATUS NTAPI PsInsertPermanentSiloContext(_In_ PVOID Silo, _In_ ULONG Slot,
                                                        _In_ PVOID Context);
NTKERNELAPI VOID NTAPI PsAttachSiloToCurrentThread(_In_ PVOID Silo);
NTKERNELAPI NTSTATUS NTAPI RtlInsertUnicodePrefix(_In_ PVOID Table, _In_ PVOID Prefix);
NTKERNELAPI PVOID NTAPI RtlFindUnicodePrefix(_In_ PVOID Table, _In_ PVOID Name,
                                             _In_ ULONG CaseInsensitiveIndex);
NTKERNELAPI VOID NTAPI RtlRemoveUnicodePrefix(_In_ PVOID Table, _In_ PVOID Prefix);

#define Npfs_POOL_TAG 0x7366704eu
#define Npfs_MAX_OBJECTS 64

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\NamedPipe";
static const WCHAR g_NamespaceName[] = L"NamedPipe";
static const WCHAR g_ParametersKey[] = L"Npfs\\Parameters";

typedef struct Npfs_OBJECT {
    UNICODE_STRING  Name;               /* uppercased for the prefix table */
    LIST_ENTRY      NameTableEntry;     /* RtlInsertUnicodePrefix */
    GUID            ObjectId;
    ULONG           ReferenceCount;
    ULONG           OpenCount;
    PVOID           SecurityDescriptor;
    PVOID           SiloContext;
    BOOLEAN         PendingDelete;
} Npfs_OBJECT, *PNpfs_OBJECT;

typedef struct Npfs_BASE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PVOID           NameTable;          /* UNICODE_PREFIX_TABLE */
    LIST_ENTRY      Objects;
    ULONG           ObjectCount;
    ULONG           CompatFlags;        /* Npfs\Parameters\CompatFlags */
} Npfs_BASE, *PNpfs_BASE;

static Npfs_BASE g_Npfs;

/* ------------------------------------------------------------------ */
/* Name resolution                                                   */
/* ------------------------------------------------------------------ */

/*
 * The namespace is a case-insensitive prefix table: the requested name is
 * uppercased and looked up, which is why RtlUpcaseUnicodeString is imported.
 * GAP: the object header layout.
 */
static NTSTATUS
Npfs_LookupObject(_Inout_ PNpfs_BASE Base, _In_ PUNICODE_STRING RequestedName,
                     _Out_ PNpfs_OBJECT *Found)
{
    UNICODE_STRING upper;
    PVOID match;

    UNREFERENCED_PARAMETER(Base);

    upper = *RequestedName;
    if (NT_SUCCESS(RtlUpcaseUnicodeString(&upper, RequestedName, TRUE))) {
        match = RtlFindUnicodePrefix(Base->NameTable, &upper, 0);
        (VOID)&g_NamespaceName;
        if (match != NULL) {
            *Found = CONTAINING_RECORD(match, Npfs_OBJECT, NameTableEntry);
            return STATUS_SUCCESS;
        }
    }
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

static NTSTATUS
Npfs_CreateObject(_Inout_ PNpfs_BASE Base, _In_ PUNICODE_STRING Name,
                     _Out_ PNpfs_OBJECT *Created)
{
    PNpfs_OBJECT object;
    KIRQL irql;
    UNICODE_STRING upper;

    object = (PNpfs_OBJECT)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*object),
                                              Npfs_POOL_TAG);
    if (object == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(object, sizeof(*object));

    if (!NT_SUCCESS(RtlUpcaseUnicodeString(&upper, Name, TRUE))) {
        ExFreePoolWithTag(object, Npfs_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    object->Name = upper;

    KeAcquireSpinLock(&Base->Lock, &irql);
    if (Base->ObjectCount >= Npfs_MAX_OBJECTS) {
        KeReleaseSpinLock(&Base->Lock, irql);
        ExFreePoolWithTag(object, Npfs_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlInsertUnicodePrefix(Base->NameTable, &object->NameTableEntry);
    InsertTailList(&Base->Objects, &object->NameTableEntry);
    Base->ObjectCount++;
    KeReleaseSpinLock(&Base->Lock, irql);

    *Created = object;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Security                                                          */
/* ------------------------------------------------------------------ */

/*
 * Every object carries its own descriptor, and a server-side operation is
 * authorised against the CLIENT's token - hence the impersonation imports.
 * GAP: the object header and where the impersonation happens.
 */
static NTSTATUS
Npfs_CheckAccess(_In_ PNpfs_OBJECT Object, _In_ PACCESS_STATE AccessState,
                    _In_ ACCESS_MASK DesiredAccess)
{
    UNREFERENCED_PARAMETER(Object);
    UNREFERENCED_PARAMETER(AccessState);
    UNREFERENCED_PARAMETER(DesiredAccess);

    /* GAP: SeAccessCheck against Object->SecurityDescriptor with the
     * SeCreateClientSecurity/SeImpersonateClientEx pair. */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Silo (container) namespaces                                       */
/* ------------------------------------------------------------------ */

/*
 * One namespace per container: the silo context holds the root object for that
 * container, which is why the whole Ps*SiloContext family is imported.
 * GAP: the context layout.
 */
static NTSTATUS
Npfs_InitializeSilo(_Inout_ PNpfs_BASE Base, _In_ PVOID Silo, _In_ ULONG Slot)
{
    PVOID context = NULL;
    NTSTATUS status;

    status = PsCreateSiloContext(Silo, sizeof(Npfs_OBJECT), NULL, &context);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = PsInsertPermanentSiloContext(Silo, Slot, context);
    if (NT_SUCCESS(status)) {
        Base->ObjectCount = Base->ObjectCount;      /* context retained */
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
Npfs_Create(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PNpfs_BASE base = (PNpfs_BASE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    PNpfs_OBJECT created = NULL;
    NTSTATUS status;

    if (stack->FileObject != NULL && stack->FileObject->FileName.Length > 0) {
        status = Npfs_CreateObject(base, &stack->FileObject->FileName, &created);
        if (NT_SUCCESS(status) && stack->FileObject->FileName.Length > 0) {
            stack->FileObject->FsContext = created;
        }
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = (status == STATUS_SUCCESS) ? FILE_OPENED : 0;
    } else {
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = FILE_OPENED;
    }

    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
Npfs_Close(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Npfs, sizeof(g_Npfs));
    KeInitializeSpinLock(&g_Npfs.Lock);
    InitializeListHead(&g_Npfs.Objects);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, sizeof(Npfs_BASE), &name,
                            FILE_DEVICE_NAMED_PIPE, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Npfs.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Npfs;

    (VOID)&Npfs_LookupObject;
    (VOID)&Npfs_CheckAccess;
    (VOID)&Npfs_InitializeSilo;
    (VOID)g_ParametersKey;
    (VOID)FsRtlIsNameInExpression;
    (VOID)SeAssignSecurity;
    (VOID)SeQueryInformationToken;
    (VOID)SeCreateClientSecurity;
    (VOID)SeImpersonateClientEx;
    (VOID)PsAttachSiloToCurrentThread;
    /* The namespace lock is an EX_PUSH_LOCK in the original; this DDK header
     * set does not expose the push-lock API, so it is recorded, not stubbed. */
    (VOID)MmUserProbeAddress;
    (VOID)ProbeForWrite;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = Npfs_Create;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = Npfs_Close;
    return STATUS_SUCCESS;
}
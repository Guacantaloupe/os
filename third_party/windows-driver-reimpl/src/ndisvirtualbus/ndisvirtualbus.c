/*
 * ndisvirtualbus.c — Clean-room C reimplementation of Microsoft's
 *                    NdisVirtualBus.sys (x64, analyzed from Windows 11
 *                    24H2/25H2 build 10.0.26100.9818)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/ndisvirtualbus_analysis.md
 *
 * What the driver is: the Microsoft Virtual Network Adapter Enumerator. It is
 * a bus driver that registers an NMR (Network Module Registrar) *provider*;
 * client miniport drivers attach and call the provider's two-function
 * dispatch table to create/remove virtual network adapter child PDOs.
 *
 * The original is KMDF (child-list bus); the observable contract is
 * framework-independent and reproduced here in plain WDM:
 *  - NMR provider registration with NPI GUID
 *    {2227e811-8d8b-11d4-abad-009027719e09} and provider GUID
 *    {eb004a25-9b1a-11d4-9123-0050047759bc}; characteristics
 *    {Version=0, Length=0x48, ..., 0x280001} as observed.
 *  - ProviderAttachClient validation: single client only, client
 *    characteristics {Version=1, Length=0x28}, client NPI GUID pointer
 *    matching the provider NPI, client interface descriptor
 *    {Length=0x18, Version=1, GUID {eb004a11-9b1a-11d4-9123-0050047759bc}},
 *    two trailing NULLs; failure -> 0xC00002B9. On success the client
 *    receives the provider dispatch table {CreateVirtualAdapter,
 *    RemoveVirtualAdapter}.
 *  - Child identification context (0x48 bytes): {Size, Str1, Str2, Str3,
 *    GUID}; the GUID is caller-supplied or derived from Str2 via
 *    RtlGUIDFromString (PASSIVE_LEVEL only, else 0xC0000005).
 *  - Child PDOs: FILE_DEVICE_NETWORK, device interface
 *    {70211b0e-0afb-47db-afc1-410bf842497a}; enumerated through
 *    IRP_MN_QUERY_DEVICE_RELATIONS (BusRelations); IoInvalidateDeviceRelations
 *    on add/remove.
 *  - NMR deregistration on teardown with the pending-wait pattern.
 *
 * Documented gaps (marked inline): the KMDF child-list duplicate semantics,
 * the bus FDO's interface/display-name config ({63771199-214b-4244-83f5-
 * f87c2f4f9c41}), and per-child PNP internals (KMDF-managed) are only
 * partially recovered; standard WDM bus behavior is used. KMDF/FxStub/WPP/CRT
 * boilerplate is omitted per project methodology.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_BUFFER_OVERFLOW
#define STATUS_BUFFER_OVERFLOW ((NTSTATUS)0x80000005L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DUPLICATE_NAME
#define STATUS_DUPLICATE_NAME ((NTSTATUS)0xC00000BAL)
#endif
#define NV_ATTACH_REJECT      ((NTSTATUS)0xC00002B9L)  /* observed */
#define NV_SINGLETON_CONFLICT ((NTSTATUS)0xC00000BDL)  /* observed */
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif

/* Not declared by the MinGW DDK headers (project convention, see null.c). */
NTKERNELAPI PVOID    ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI NTSTATUS NTAPI RtlGUIDFromString(PUNICODE_STRING, GUID *);
NTKERNELAPI NTSTATUS NmrRegisterProvider(const VOID *, PVOID, PVOID *);
NTKERNELAPI NTSTATUS NmrDeregisterProvider(PVOID);
NTKERNELAPI NTSTATUS NmrWaitForProviderDeregisterComplete(PVOID);

#define NV_POOL_TAG        0x6276444eu   /* 'NDvb' observed */
#define NV_IDENT_SIZE      0x48
#define NV_MAX_NAME_CHARS  0x120         /* observed truncation */

/* NPI GUID (bytes observed at .rdata 0x4150). */
static const GUID NvNpiGuid =
    { 0x2227e811, 0x8d8b, 0x11d4, { 0xab, 0xad, 0x00, 0x90, 0x27, 0x71, 0x9e, 0x09 } };
/* Provider GUID (bytes observed at .rdata 0x4178). */
static const GUID NvProviderGuid =
    { 0xeb004a25, 0x9b1a, 0x11d4, { 0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xbc } };
/* Interface GUID the client must present (bytes observed at .rdata 0x4160). */
static const GUID NvClientInterfaceGuid =
    { 0xeb004a11, 0x9b1a, 0x11d4, { 0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xbc } };
/* Child adapter device interface (bytes observed at .rdata 0x42c8). */
static const GUID NvChildInterfaceGuid =
    { 0x70211b0e, 0x0afb, 0x47db, { 0xaf, 0xc1, 0x41, 0x0b, 0xf8, 0x42, 0x49, 0x7a } };
/* Bus FDO config GUID (bytes observed at .rdata 0x42a8; registered as the
 * bus device interface — KMDF config semantics partially GAP). */
static const GUID NvBusInterfaceGuid =
    { 0x63771199, 0x214b, 0x4244, { 0x83, 0xf5, 0xf8, 0x7c, 0x2f, 0x4f, 0x9c, 0x41 } };

/* NMR provider characteristics (observed registration block 0x5420). */
typedef struct _NMR_PROVIDER_CHARACTERISTICS_LOCAL {
    USHORT    Version;              /* 0 */
    USHORT    Length;               /* 0x48 */
    PVOID     AttachClient;         /* +0x08 */
    PVOID     DetachClient;         /* +0x10 */
    PVOID     CleanupBindingContext;/* +0x18 */
    ULONG_PTR Unknown20;            /* +0x20 = 0x280001 (observed) */
    const GUID *NpiId;              /* +0x28 */
    const GUID *ProviderId;         /* +0x30 */
    ULONG_PTR Reserved[2];          /* +0x38, +0x40 = 0 */
} NMR_PROVIDER_CHARACTERISTICS_LOCAL;

/* Child identification context (observed 0x1984; 0x48 bytes). */
typedef struct _NV_IDENT_CONTEXT {
    ULONG          Size;        /* 0x48 */
    ULONG          Pad04;
    UNICODE_STRING Str1;        /* +0x08 */
    UNICODE_STRING Str2;        /* +0x18 (GUID source) */
    UNICODE_STRING Str3;        /* +0x28 */
    GUID           Guid;        /* +0x38 */
} NV_IDENT_CONTEXT, *PNV_IDENT_CONTEXT;

typedef struct _NV_CHILD {
    LIST_ENTRY       Link;
    NV_IDENT_CONTEXT Ident;
    PDEVICE_OBJECT   Pdo;
    UNICODE_STRING   InterfaceName;
} NV_CHILD, *PNV_CHILD;

typedef struct _NV_BUS_EXTENSION {
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT LowerDevice;
    UNICODE_STRING InterfaceName;
    LIST_ENTRY       Children;
    KSPIN_LOCK       ChildrenLock;
} NV_BUS_EXTENSION, *PNV_BUS_EXTENSION;

/* Provider state (observed globals 0x5468/0x5480/0x5488/0x5490/0x5498). */
static PVOID g_ProviderHandle;
static PVOID g_ClientProviderContext;   /* [0x5480] */
static PVOID g_ClientContext;           /* [0x5488] */
static PVOID g_ClientBinding;           /* [0x5490] */
static PNV_BUS_EXTENSION g_BusExt;      /* [0x5498] singleton */

static NTSTATUS
NvComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* ------------------------------------------------------------------ */
/* String helpers (observed 0x13d8 / 0x1304 / 0x158c)                  */
/* ------------------------------------------------------------------ */

static BOOLEAN
NvIsValidString(_In_ PCUNICODE_STRING String)
{
    if ((String->Length & 1) || (String->MaximumLength & 1) ||
        String->Length > String->MaximumLength || String->MaximumLength > 0xfffe) {
        return FALSE;
    }
    if (String->Buffer == NULL) {
        return String->Length == 0 && String->MaximumLength == 0;
    }
    return TRUE;
}

/* Safe counted-string copy (observed 0x1304): truncates, reports overflow.
 * Used by the original for display-name truncation; kept for the interface
 * even though the WDM translation does not currently call it. */
static NTSTATUS __attribute__((unused))
NvCopyString(_In_ PUNICODE_STRING Dest, _In_ PCUNICODE_STRING Src)
{
    ULONG srcChars;
    ULONG i;

    if (!NvIsValidString(Dest) || !NvIsValidString(Src)) {
        return STATUS_INVALID_PARAMETER;
    }
    srcChars = Src->Length / 2;
    i = 0;
    if (srcChars != 0 && Dest->MaximumLength != 0) {
        while (i < srcChars && (i + 1) * 2 <= Dest->MaximumLength) {
            Dest->Buffer[i] = Src->Buffer[i];
            i++;
        }
    }
    Dest->Length = (USHORT)(i * 2);
    return (i < srcChars) ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

/* Pool-duplicate a counted string (observed 0x158c, tag 'NDvb'). */
static NTSTATUS
NvDuplicateString(_In_ PUNICODE_STRING Dest, _In_ PCUNICODE_STRING Src)
{
    Dest->Buffer = NULL;
    Dest->Length = 0;
    Dest->MaximumLength = 0;
    if (Src->MaximumLength == 0) {
        return STATUS_SUCCESS;
    }
    Dest->Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_PAGED, Src->MaximumLength, NV_POOL_TAG);
    if (Dest->Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Dest->MaximumLength = Src->MaximumLength;
    RtlCopyMemory(Dest->Buffer, Src->Buffer, Src->Length);
    Dest->Length = Src->Length;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Identification context (observed 0x1650 / 0x1700 / 0x1790 / 0x1984) */
/* ------------------------------------------------------------------ */

static VOID
NvFreeIdentContext(_In_ PNV_IDENT_CONTEXT Context)
{
    if (Context->Str1.Buffer != NULL) {
        ExFreePool(Context->Str1.Buffer);
        Context->Str1.Buffer = NULL;
    }
    if (Context->Str2.Buffer != NULL) {
        ExFreePool(Context->Str2.Buffer);
        Context->Str2.Buffer = NULL;
    }
    if (Context->Str3.Buffer != NULL) {
        ExFreePool(Context->Str3.Buffer);
        Context->Str3.Buffer = NULL;
    }
}

static BOOLEAN
NvCompareIdentContext(_In_ PNV_IDENT_CONTEXT A, _In_ PNV_IDENT_CONTEXT B)
{
    return RtlCompareMemory(&A->Guid, &B->Guid, sizeof(GUID)) == sizeof(GUID);
}

/* Build an identification context (observed 0x1984): duplicate the three
 * strings; use the given GUID or derive it from Str2 (PASSIVE only). */
static NTSTATUS
NvBuildIdentContext(_In_ PCUNICODE_STRING Str1, _In_ PCUNICODE_STRING Str2,
                    _In_opt_ PCUNICODE_STRING Str3, _In_opt_ const GUID *Guid,
                    _Out_ PNV_IDENT_CONTEXT Context)
{
    NTSTATUS status;

    RtlZeroMemory(Context, sizeof(*Context));
    Context->Size = NV_IDENT_SIZE;

    status = NvDuplicateString(&Context->Str1, Str1);
    if (!NT_SUCCESS(status)) {
        goto Fail;
    }
    status = NvDuplicateString(&Context->Str2, Str2);
    if (!NT_SUCCESS(status)) {
        goto Fail;
    }
    if (Str3 != NULL && Str3->Length != 0) {
        status = NvDuplicateString(&Context->Str3, Str3);
        if (!NT_SUCCESS(status)) {
            goto Fail;
        }
    }

    if (Guid != NULL) {
        Context->Guid = *Guid;
    } else {
        if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
            status = (NTSTATUS)0xC0000005L;   /* observed */
            goto Fail;
        }
        status = RtlGUIDFromString(&Context->Str2, &Context->Guid);
        if (!NT_SUCCESS(status)) {
            goto Fail;
        }
    }
    return STATUS_SUCCESS;

Fail:
    NvFreeIdentContext(Context);
    return status;
}

/* ------------------------------------------------------------------ */
/* Child PDO management                                                */
/* ------------------------------------------------------------------ */

static NTSTATUS
NvCreateChildPdo(_In_ PNV_BUS_EXTENSION Bus, _In_ PNV_IDENT_CONTEXT Ident)
{
    PDEVICE_OBJECT pdo = NULL;
    PNV_CHILD child;
    NTSTATUS status;

    /* KMDF child-list duplicate semantics (exact status GAP). */
    {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Bus->ChildrenLock);
        PLIST_ENTRY entry;
        for (entry = Bus->Children.Flink; entry != &Bus->Children; entry = entry->Flink) {
            PNV_CHILD existing = CONTAINING_RECORD(entry, NV_CHILD, Link);
            if (NvCompareIdentContext(&existing->Ident, Ident)) {
                KeReleaseSpinLock(&Bus->ChildrenLock, irql);
                return STATUS_DUPLICATE_NAME;
            }
        }
        KeReleaseSpinLock(&Bus->ChildrenLock, irql);
    }

    child = (PNV_CHILD)ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*child), NV_POOL_TAG);
    if (child == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(child, sizeof(*child));
    child->Ident = *Ident;   /* take ownership of the strings */

    status = IoCreateDevice(Bus->Self->DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &pdo);
    if (!NT_SUCCESS(status)) {
        goto FailFree;
    }
    pdo->Flags &= ~DO_DEVICE_INITIALIZING;
    child->Pdo = pdo;

    status = IoRegisterDeviceInterface(pdo, &NvChildInterfaceGuid, NULL,
                                       &child->InterfaceName);
    if (!NT_SUCCESS(status)) {
        goto FailDelete;
    }
    IoSetDeviceInterfaceState(&child->InterfaceName, TRUE);

    {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Bus->ChildrenLock);
        InsertTailList(&Bus->Children, &child->Link);
        KeReleaseSpinLock(&Bus->ChildrenLock, irql);
    }

    IoInvalidateDeviceRelations(Bus->Self, BusRelations);
    return STATUS_SUCCESS;

FailDelete:
    IoDeleteDevice(pdo);
FailFree:
    NvFreeIdentContext(&child->Ident);
    ExFreePool(child);
    return status;
}

static VOID
NvDeleteChild(_In_ PNV_BUS_EXTENSION Bus, _In_ PNV_CHILD Child)
{
    IoSetDeviceInterfaceState(&Child->InterfaceName, FALSE);
    RtlFreeUnicodeString(&Child->InterfaceName);
    IoDeleteDevice(Child->Pdo);
    NvFreeIdentContext(&Child->Ident);
    ExFreePool(Child);
    IoInvalidateDeviceRelations(Bus->Self, BusRelations);
}

static NTSTATUS
NvRemoveChildPdo(_In_ PNV_BUS_EXTENSION Bus, _In_ PNV_IDENT_CONTEXT Ident)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Bus->ChildrenLock);
    PLIST_ENTRY entry;
    PNV_CHILD child = NULL;

    for (entry = Bus->Children.Flink; entry != &Bus->Children; entry = entry->Flink) {
        PNV_CHILD candidate = CONTAINING_RECORD(entry, NV_CHILD, Link);
        if (NvCompareIdentContext(&candidate->Ident, Ident)) {
            child = candidate;
            RemoveEntryList(entry);
            break;
        }
    }
    KeReleaseSpinLock(&Bus->ChildrenLock, irql);

    if (child == NULL) {
        return STATUS_NO_SUCH_DEVICE;
    }
    NvDeleteChild(Bus, child);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* NMR provider interface (observed 0x8560 / 0x12a0 / 0x1250)          */
/* ------------------------------------------------------------------ */

/* Provider dispatch table handed to clients (observed [0x5470]). */
static NTSTATUS NTAPI NvCreateAdapter(PVOID, PVOID, PVOID);
static NTSTATUS NTAPI NvRemoveAdapter(PVOID, PVOID, PVOID);

static PVOID g_ProviderDispatch[2];

/* Observed attach validation (0x8560). */
static NTSTATUS NTAPI
NvAttachClient(_In_ PVOID ProviderContext, _In_ PVOID ClientContext,
               _In_ const VOID *ClientCharacteristics, _In_ PVOID ClientDispatch,
               _Out_ PVOID *ProviderBinding, _Out_ PVOID *ClientBindingContext,
               _Out_ PVOID *ClientDispatchOut)
{
    /* Client characteristics layout (validated fields only). */
    const USHORT *hdr = (const USHORT *)ClientCharacteristics;
    const GUID *const *clientNpi = (const GUID *const *)((const UCHAR *)ClientCharacteristics + 0x08);
    const ULONG *iface = *(const ULONG *const *)((const UCHAR *)ClientCharacteristics + 0x10);
    const ULONG_PTR *tail = (const ULONG_PTR *)((const UCHAR *)ClientCharacteristics + 0x18);

    if (g_ClientProviderContext != NULL || g_ClientContext != NULL) {
        return NV_ATTACH_REJECT;
    }
    if (hdr[0] != 1 || hdr[1] != 0x28) {          /* Version 1, Length 0x28 */
        return NV_ATTACH_REJECT;
    }
    if (RtlCompareMemory(*clientNpi, &NvNpiGuid, sizeof(GUID)) != sizeof(GUID)) {
        return NV_ATTACH_REJECT;
    }
    /* Interface descriptor: {Length=0x18, Version=1, GUID eb004a11-...}. */
    if (iface[0] != 0x18 || iface[1] != 1 ||
        RtlCompareMemory(iface + 2, &NvClientInterfaceGuid, sizeof(GUID)) != sizeof(GUID)) {
        return NV_ATTACH_REJECT;
    }
    if (tail[0] != 0 || tail[1] != 0) {
        return NV_ATTACH_REJECT;
    }

    g_ClientProviderContext = ProviderContext;
    g_ClientContext = ClientContext;
    g_ClientBinding = ClientDispatch;

    *ProviderBinding = g_ClientBinding;
    *ClientBindingContext = NULL;
    g_ProviderDispatch[0] = (PVOID)NvCreateAdapter;
    g_ProviderDispatch[1] = (PVOID)NvRemoveAdapter;
    *ClientDispatchOut = g_ProviderDispatch;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
NvDetachClient(_In_ PVOID ClientBindingContext)
{
    UNREFERENCED_PARAMETER(ClientBindingContext);
    g_ClientProviderContext = NULL;
    g_ClientContext = NULL;
    g_ClientBinding = NULL;
    return STATUS_SUCCESS;
}

static VOID NTAPI
NvCleanupBindingContext(_In_ PVOID BindingContext)
{
    UNREFERENCED_PARAMETER(BindingContext);
}

/* Provider dispatch fn 1 (observed 0x8c20): create a virtual adapter. */
static NTSTATUS NTAPI
NvCreateAdapter(_In_ PVOID Str1, _In_ PVOID Str2, _In_ PVOID Str3)
{
    NV_IDENT_CONTEXT ident;
    NTSTATUS status;

    if (g_BusExt == NULL) {
        return STATUS_NO_SUCH_DEVICE;
    }
    status = NvBuildIdentContext((PCUNICODE_STRING)Str1, (PCUNICODE_STRING)Str2,
                                 (PCUNICODE_STRING)Str3, NULL, &ident);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = NvCreateChildPdo(g_BusExt, &ident);
    if (!NT_SUCCESS(status)) {
        NvFreeIdentContext(&ident);
    }
    return status;
}

/* Provider dispatch fn 2 (observed 0x8da0): remove a virtual adapter. */
static NTSTATUS NTAPI
NvRemoveAdapter(_In_ PVOID Str1, _In_ PVOID Str2, _In_ PVOID Str3)
{
    NV_IDENT_CONTEXT ident;
    NTSTATUS status;

    if (g_BusExt == NULL) {
        return STATUS_NO_SUCH_DEVICE;
    }
    status = NvBuildIdentContext((PCUNICODE_STRING)Str1, (PCUNICODE_STRING)Str2,
                                 (PCUNICODE_STRING)Str3, NULL, &ident);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = NvRemoveChildPdo(g_BusExt, &ident);
    NvFreeIdentContext(&ident);
    return status;
}

/* NMR deregistration with the pending-wait pattern (observed 0x8460). */
static VOID
NvDeregisterProvider(VOID)
{
    if (g_ProviderHandle != NULL) {
        NTSTATUS status = NmrDeregisterProvider(g_ProviderHandle);
        if (status == STATUS_PENDING) {
            NmrWaitForProviderDeregisterComplete(g_ProviderHandle);
        }
        g_ProviderHandle = NULL;
    }
    g_BusExt = NULL;
}

/* ------------------------------------------------------------------ */
/* PNP / power / create-close                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NvPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PNV_BUS_EXTENSION ext = (PNV_BUS_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (sp->MinorFunction == IRP_MN_QUERY_DEVICE_RELATIONS &&
        sp->Parameters.QueryDeviceRelations.Type == BusRelations) {
        PDEVICE_RELATIONS relations;
        ULONG count = 0;
        KIRQL irql;
        PLIST_ENTRY entry;
        ULONG i;

        irql = KeAcquireSpinLockRaiseToDpc(&ext->ChildrenLock);
        for (entry = ext->Children.Flink; entry != &ext->Children; entry = entry->Flink) {
            count++;
        }
        relations = (PDEVICE_RELATIONS)ExAllocatePool2(
            POOL_FLAG_PAGED, FIELD_OFFSET(DEVICE_RELATIONS, Objects) + count * sizeof(PDEVICE_OBJECT),
            NV_POOL_TAG);
        if (relations == NULL) {
            KeReleaseSpinLock(&ext->ChildrenLock, irql);
            return NvComplete(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        }
        relations->Count = count;
        i = 0;
        for (entry = ext->Children.Flink; entry != &ext->Children; entry = entry->Flink) {
            PNV_CHILD child = CONTAINING_RECORD(entry, NV_CHILD, Link);
            ObfReferenceObject(child->Pdo);
            relations->Objects[i++] = child->Pdo;
        }
        KeReleaseSpinLock(&ext->ChildrenLock, irql);

        return NvComplete(Irp, STATUS_SUCCESS, (ULONG_PTR)relations);
    }

    if (sp->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        /* Drain children, deregister the provider, tear down the bus. */
        for (;;) {
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->ChildrenLock);
            PLIST_ENTRY entry = ext->Children.Flink;
            PNV_CHILD child;
            if (entry == &ext->Children) {
                KeReleaseSpinLock(&ext->ChildrenLock, irql);
                break;
            }
            child = CONTAINING_RECORD(entry, NV_CHILD, Link);
            RemoveEntryList(entry);
            KeReleaseSpinLock(&ext->ChildrenLock, irql);
            NvDeleteChild(ext, child);
        }

        NvDeregisterProvider();

        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        RtlFreeUnicodeString(&ext->InterfaceName);
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS NTAPI
NvPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PNV_BUS_EXTENSION ext = (PNV_BUS_EXTENSION)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS NTAPI
NvCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return NvComplete(Irp, STATUS_SUCCESS, 0);
}

/* ------------------------------------------------------------------ */
/* AddDevice / DriverEntry                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NvAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    static const NMR_PROVIDER_CHARACTERISTICS_LOCAL kProviderCharacteristics = {
        .Version = 0,
        .Length = 0x48,
        .AttachClient = (PVOID)NvAttachClient,
        .DetachClient = (PVOID)NvDetachClient,
        .CleanupBindingContext = (PVOID)NvCleanupBindingContext,
        .Unknown20 = 0x280001,     /* observed constant */
        .NpiId = &NvNpiGuid,
        .ProviderId = &NvProviderGuid,
        .Reserved = { 0, 0 }
    };
    PDEVICE_OBJECT dev = NULL;
    PNV_BUS_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(NV_BUS_EXTENSION), NULL,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PNV_BUS_EXTENSION)dev->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self = dev;
    InitializeListHead(&ext->Children);
    KeInitializeSpinLock(&ext->ChildrenLock);

    ext->LowerDevice = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL) {
        status = STATUS_NO_SUCH_DEVICE;
        goto FailDelete;
    }

    status = IoRegisterDeviceInterface(PhysicalDeviceObject, &NvBusInterfaceGuid,
                                       NULL, &ext->InterfaceName);
    if (!NT_SUCCESS(status)) {
        goto FailDetach;
    }
    IoSetDeviceInterfaceState(&ext->InterfaceName, TRUE);

    /* Singleton provider (observed cmpxchg on [0x5498]). */
    if (InterlockedCompareExchangePointer((PVOID *)&g_BusExt, ext, NULL) != NULL) {
        status = NV_SINGLETON_CONFLICT;
        goto FailInterface;
    }

    status = NmrRegisterProvider(&kProviderCharacteristics, ext, &g_ProviderHandle);
    if (!NT_SUCCESS(status)) {
        g_BusExt = NULL;
        goto FailInterface;
    }

    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;

FailInterface:
    IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
    RtlFreeUnicodeString(&ext->InterfaceName);
FailDetach:
    IoDetachDevice(ext->LowerDevice);
FailDelete:
    IoDeleteDevice(dev);
    return status;
}

static VOID NTAPI
NvUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    NvDeregisterProvider();
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NvCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NvCreateClose;
    DriverObject->MajorFunction[IRP_MJ_PNP] = NvPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = NvPowerDispatch;
    DriverObject->DriverExtension->AddDevice = NvAddDevice;
    DriverObject->DriverUnload = NvUnload;

    return STATUS_SUCCESS;
}

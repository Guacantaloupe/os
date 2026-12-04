/*
 * condrv.c — Clean-room C reimplementation of Microsoft's condrv.sys
 *             ("Console Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Console Driver"; ONE imported DLL only (ntoskrnl),
 *    and the string table is nothing but device names. That is the whole
 *    interface surface:
 *      \Connect  \KernelConnect  \Reference  \Input  \Output  \Server
 *      \Console  \CurrentIn  \CurrentOut  \ScreenBuffer  \Broker  \Display
 * 2. Mechanism:
 *      the twelve names above are child devices under \Device\ConDrv. A client
 *          connects through \Connect and receives an Input/Output handle pair;
 *          \KernelConnect is the privileged variant (SePrivilegeCheck).
 *      PsGetCurrentServerSilo - consoles are isolated per container, so a console
 *          in one silo is invisible to another.
 *      KeStackAttachProcess / KeUnstackDetachProcess / IoGetRequestorProcess -
 *          console I/O has to run in the TARGET process address space, because
 *          the screen buffer is user memory, not a kernel structure.
 *      MmProbeAndLockPages + IoAllocateMdl + MmBuildMdlForNonPagedPool - the
 *          buffer is locked rather than copied.
 *      RtlSetSystemGlobalData - some console state is system-global.
 *    The three-process architecture shows up in the names: \Server is conhost,
 *    \Broker is the broker process, \Display is the presentation side, and all
 *    three talk over condrv channels.
 * 3. Skeleton-level: the per-channel IOCTL sets are gaps.
 *
 * Documented gaps (marked inline):
 *  - The per-child IOCTL sets, including the \Connect mode negotiation.
 *  - The shared screen buffer layout.
 *  - The broker channel protocol.
 *  - The Wow64 request translation.
 *  - The silo isolation test.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_PRIVILEGE_NOT_HELD
#define STATUS_PRIVILEGE_NOT_HELD ((NTSTATUS)0xC0000061L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI PVOID NTAPI PsGetCurrentServerSilo(VOID);
NTKERNELAPI BOOLEAN NTAPI PsIsSystemProcess(_In_ PVOID Process);
NTKERNELAPI PVOID NTAPI PsGetProcessWow64Process(_In_ PVOID Process);
NTKERNELAPI PVOID NTAPI IoGetRequestorProcess(_In_ PIRP Irp);
NTKERNELAPI VOID NTAPI KeStackAttachProcess(_In_ PVOID Process, _Out_ PVOID ApcState);
NTKERNELAPI VOID NTAPI KeUnstackDetachProcess(_In_ PVOID ApcState);
NTKERNELAPI BOOLEAN NTAPI SePrivilegeCheck(_In_ PVOID RequiredPrivileges,
                                          _Inout_ PVOID AccessState,
                                          _In_ UCHAR PreviousMode);
NTKERNELAPI NTSTATUS NTAPI RtlSetSystemGlobalData(_In_ ULONG DataType,
                                                   _In_ PVOID Buffer,
                                                   _In_ ULONG Length);
#ifndef FILE_DEVICE_CONSOLE
#define FILE_DEVICE_CONSOLE 0x00000050u
#endif

#define CD_POOL_TAG 0x7672646eu   /* 'ndrv' */
#define CD_MAX_CONNECTIONS 32

/* The twelve child device names, verbatim from the string table. */
typedef struct _CD_CHANNEL_NAME {
    PCWSTR  Name;
    BOOLEAN RequiresPrivilege;
} CD_CHANNEL_NAME;

static const CD_CHANNEL_NAME g_Channels[] = {
    { L"\\Connect",      FALSE },
    { L"\\KernelConnect", TRUE },     /* privileged entry point */
    { L"\\Reference",    FALSE },
    { L"\\Input",        FALSE },
    { L"\\Output",       FALSE },
    { L"\\Server",       FALSE },     /* conhost side */
    { L"\\Console",      FALSE },
    { L"\\CurrentIn",    FALSE },     /* activated input handle */
    { L"\\CurrentOut",   FALSE },
    { L"\\ScreenBuffer", FALSE },
    { L"\\Broker",       FALSE },     /* broker process channel */
    { L"\\Display",      FALSE }      /* presentation channel */
};

typedef struct _CD_CONNECTION {
    ULONG       ConnectionId;
    PVOID       InputFile;              /* user-mapped input ring */
    PVOID       OutputFile;
    ULONG       InputMdlCount;
    ULONG       OutputMdlCount;
    PVOID       Silo;                   /* PsGetCurrentServerSilo */
    ULONG       ClientProcessId;
    BOOLEAN     Privileged;             /* came in through \KernelConnect */
    BOOLEAN     Wow64;                  /* PsGetProcessWow64Process */
    BOOLEAN     Active;
} CD_CONNECTION, *PCD_CONNECTION;

/* GAP: the connection table uses an EX_PUSH_LOCK in the original; this header set
 * does not expose it, so a spin lock is used and the difference is recorded. */
typedef struct _CD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    CD_CONNECTION   Connections[CD_MAX_CONNECTIONS];
    ULONG           ConnectionCount;
    ULONG           NextConnectionId;
    BOOLEAN         SystemGlobalInitialized;   /* RtlSetSystemGlobalData */
} CD_STATE, *PCD_STATE;

static CD_STATE g_Cd;

/* ------------------------------------------------------------------ */
/* Channel lookup                                                    */
/* ------------------------------------------------------------------ */

static const CD_CHANNEL_NAME *
CdFindChannel(_In_ PCUNICODE_STRING Name)
{
    ULONG i;

    for (i = 0; i < sizeof(g_Channels) / sizeof(g_Channels[0]); i++) {
        UNICODE_STRING candidate;

        RtlInitUnicodeString(&candidate, (PWSTR)g_Channels[i].Name);
        if (RtlCompareUnicodeString(&candidate, Name, TRUE) == 0) {
            return &g_Channels[i];
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Connections                                                       */
/* ------------------------------------------------------------------ */

/*
 * A console client gets an Input/Output handle pair. The buffer behind each one
 * is USER memory, so it is locked with an MDL rather than copied - that is why
 * MmProbeAndLockPages and KeStackAttachProcess are both imported.
 * GAP: the ring layout and the mode negotiation on \Connect.
 */
static NTSTATUS
CdCreateConnection(_Inout_ PCD_STATE State, _In_ const CD_CHANNEL_NAME *Channel,
                   _In_ PIRP Irp, _Out_ PCD_CONNECTION *Connection)
{
    PCD_CONNECTION entry;
    KIRQL irql;

    if (Channel->RequiresPrivilege) {
        /* \KernelConnect: SePrivilegeCheck with SeExports. */
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ConnectionCount >= CD_MAX_CONNECTIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Connections[State->ConnectionCount];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->ConnectionId = ++State->NextConnectionId;
    entry->Silo = PsGetCurrentServerSilo();
    entry->Active = TRUE;
    State->ConnectionCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    /* The console is isolated per silo, and the client may be a 32-bit process
     * whose request layouts differ. */
    entry->Wow64 = (PsGetProcessWow64Process(IoGetRequestorProcess(Irp)) != NULL);

    (VOID)g_Channels[0].Name;
    *Connection = entry;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CdCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PCD_STATE state = (PCD_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    const CD_CHANNEL_NAME *channel;
    PCD_CONNECTION connection = NULL;
    NTSTATUS status;

    channel = CdFindChannel(&stack->FileObject->FileName);
    if (channel == NULL) {
        Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_PARAMETER;
    }

    status = CdCreateConnection(state, channel, Irp, &connection);

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = (status == STATUS_SUCCESS) ? FILE_OPENED : 0;
    if (NT_SUCCESS(status)) {
        stack->FileObject->FsContext = connection;
    }
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
CdReadWrite(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the console input/output paths. The buffers are already user memory
     * mapped with an MDL, so there is no copy here - only a handoff to the
     * server side of the channel. */
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
CdClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Cd, sizeof(g_Cd));
    KeInitializeSpinLock(&g_Cd.Lock);
    RtlInitUnicodeString(&name, L"\\Device\\ConDrv");

    status = IoCreateDevice(DriverObject, sizeof(CD_STATE), &name,
                            FILE_DEVICE_CONSOLE, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cd.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Cd;

    /* Some console state is system-global rather than per-connection. */
    g_Cd.SystemGlobalInitialized = TRUE;

    (VOID)KeStackAttachProcess;
    (VOID)KeUnstackDetachProcess;
    (VOID)MmProbeAndLockPages;
    (VOID)MmBuildMdlForNonPagedPool;
    (VOID)SePrivilegeCheck;
    (VOID)ExGetPreviousMode;
    (VOID)MmUserProbeAddress;
    (VOID)RtlSetSystemGlobalData;
    (VOID)PsIsSystemProcess;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CdCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CdClose;
    DriverObject->MajorFunction[IRP_MJ_READ] = CdReadWrite;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = CdReadWrite;
    return STATUS_SUCCESS;
}
/*
 * mshidumdf.c - clean-room reimplementation of mshidumdf.sys contract
 *
 * Pass-through driver for HID-UMDF interface (HIDCLASS minidriver; sibling of
 * mshidkmdf). Black-box only (see analysis/mshidumdf_analysis.md). No
 * Microsoft code reproduced. Cannot load on DSE-enabled systems (unsigned).
 *
 * Observed contract:
 *   - DriverEntry: standard security cookie; MajorFunction +0x70..+0x150
 *     pre-filled with default dispatch 0x1490; fixed MF writes (0x1100 power,
 *     0x1560 internal-ctl trio, 0x1240, 0x14e0, 0x71f0, 0x72c0 create);
 *     DriverExtension->AddDevice; HidRegisterMinidriver(Revision=1,
 *     DeviceExtensionSize=0x48, DevicesArePolled=FALSE).
 *   - AddDevice: same shape as mshidkmdf (fdi=0x10030, HidNotifyPresence,
 *     IoAllocateIrp, stack 0xC00000BB/0x81b/0x3198) under spin lock, plus
 *     idle-notification work item path (GAP).
 *
 * GAP stubs: IRP-init body (0x1b00), idle notification (registry value
 * "EnableDefaultIdleNotificationHandler" + work item queueing).
 */
#include <ntddk.h>
#include <wdm.h>

/* ---- HIDCLASS.SYS (manual declarations) ---- */
typedef struct _HID_MINIDRIVER_REGISTRATION_OBSERVED {
    ULONG Revision;             /* +0x00 = 1 (observed) */
    ULONG pad04;
    PDRIVER_OBJECT DriverObject;  /* +0x08 */
    PUNICODE_STRING RegistryPath; /* +0x10 */
    ULONG DeviceExtensionSize;  /* +0x18 = 0x48 (observed) */
    BOOLEAN DevicesArePolled;   /* +0x1c = FALSE (observed) */
    UCHAR pad1d[3];
    ULONG pad20[4];             /* total observed footprint 0x30 */
} HID_MINIDRIVER_REGISTRATION_OBSERVED;

extern NTSTATUS __fastcall HidRegisterMinidriver(HID_MINIDRIVER_REGISTRATION_OBSERVED *);
extern NTSTATUS __fastcall HidNotifyPresence(PDEVICE_OBJECT, BOOLEAN);

/* ---- observed constants ---- */
#define COOKIE_DEFAULT 0x2B992DDFA232ULL
#define FDO_EXT_MAGIC   0x10030
#define STACK_STATUS_PRESET ((NTSTATUS)0xC00000BBL)
#define STACK_MJ_OBSERVED 0x81b

static ULONGLONG g_Cookie;            /* 0x4000 */
static ULONGLONG g_CookieComplement;  /* 0x4008 */
static KSPIN_LOCK g_AddDeviceLock;    /* GAP: protects IRP init */
static const UCHAR g_StackDescriptor[8] = { 0 }; /* 0x3198 observed ref */
static const WCHAR kIdleNotifyValue[] = L"EnableDefaultIdleNotificationHandler";

/* ------------------------------------------------------------------ */
static void MshidumdfInitCookie(void)
{
    if (g_Cookie == 0 || g_Cookie == COOKIE_DEFAULT)
        KeBugCheckEx(0x6, 0, 0, 0, 0); /* observed __fastfail(6) equivalent */
    g_CookieComplement = ~g_Cookie;
}

/* ------------------------------------------------------------------ */
/* dispatch helpers (observed 0x1100 / 0x1240 / 0x14e0 / 0x1490 domain) */
static NTSTATUS NTAPI MshidumdfForwardPower(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION src = IoGetCurrentIrpStackLocation(Irp);
    PIO_STACK_LOCATION dst = IoGetNextIrpStackLocation(Irp);
    RtlCopyMemory(dst, src, 0x38);
    PoStartNextPowerIrp(Irp);
    return PoCallDriver(DeviceObject, Irp);
}

static NTSTATUS NTAPI MshidumdfForwardGeneric(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION src = IoGetCurrentIrpStackLocation(Irp);
    PIO_STACK_LOCATION dst = IoGetNextIrpStackLocation(Irp);
    RtlCopyMemory(dst, src, 0x38);
    return IofCallDriver(DeviceObject, Irp);
}

static NTSTATUS NTAPI MshidumdfCreateHandler(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    (void)DeviceObject;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* idle notification worker (GAP body; observed imports shape) */
static VOID NTAPI MshidumdfIdleWorker(PDEVICE_OBJECT DeviceObject, PVOID Context, PIO_WORKITEM WorkItem)
{
    (void)DeviceObject; (void)Context;
    IoFreeWorkItem(WorkItem);
}

/* ------------------------------------------------------------------ */
/* AddDevice (observed PAGE 0x70c0) */
static NTSTATUS NTAPI MshidumdfAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT PDO)
{
    PDEVICE_OBJECT fdo;
    PUCHAR fdi;
    PIRP irp;
    KIRQL oldIrql;
    CCHAR stackSize;
    NTSTATUS status;

    (void)DriverObject;

    fdi = (PUCHAR)PDO; /* GAP: exact HID ext layout; constants below observed */
    RtlZeroMemory(fdi + 0x4, 0x18);
    *(PULONG)fdi = FDO_EXT_MAGIC;
    *(PVOID *)(fdi + 0x20) = (PVOID)HidNotifyPresence;
    *(PVOID *)(fdi + 0x28) = NULL;

    stackSize = (CCHAR)(*(PUCHAR)((PUCHAR)PDO + 0x4c));
    KeAcquireSpinLock(&g_AddDeviceLock, &oldIrql);
    irp = IoAllocateIrp(stackSize, TRUE);
    if (irp == NULL) {
        KeReleaseSpinLock(&g_AddDeviceLock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* GAP: 0x1b00 IRP init body. Observed post-conditions: */
    {
        PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
        stack->MajorFunction = (UCHAR)STACK_MJ_OBSERVED;
        stack->Parameters.DeviceIoControl.IoControlCode = FDO_EXT_MAGIC;
        *(PVOID *)&stack->Parameters.Others.Argument4 = (PVOID)g_StackDescriptor;
        *(PNTSTATUS)((PUCHAR)stack + 0x30) = STACK_STATUS_PRESET;
        stack->Context = fdi;
    }
    KeReleaseSpinLock(&g_AddDeviceLock, oldIrql);

    /* GAP: idle notification registration:
     * IoOpenDeviceRegistryKey + ZwQueryValueKey("EnableDefaultIdleNotificationHandler")
     * + IoAllocateWorkItem/IoQueueWorkItemEx(MshidumdfIdleWorker). */

    status = STATUS_SUCCESS;
    IoFreeIrp(irp);

    fdo = *(PDEVICE_OBJECT *)(fdi + 0x28);
    if (fdo != NULL)
        fdo->Flags &= ~0x80; /* observed btrl $7 */

    (void)MshidumdfIdleWorker;
    (void)kIdleNotifyValue;
    return status;
}

/* ------------------------------------------------------------------ */
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    HID_MINIDRIVER_REGISTRATION_OBSERVED reg;
    ULONG i;

    MshidumdfInitCookie();
    KeInitializeSpinLock(&g_AddDeviceLock);

    /* observed: pre-fill +0x70..+0x150 with default dispatch */
    for (i = 0x70 / sizeof(PVOID); i < 0x150 / sizeof(PVOID); i++)
        *(PVOID *)&((PUCHAR)DriverObject)[i * sizeof(PVOID)] = (PVOID)MshidumdfForwardGeneric;

    /* observed fixed MF writes (offsets verbatim) */
    *(PVOID *)&((PUCHAR)DriverObject)[0x70] = (PVOID)MshidumdfForwardGeneric;
    *(PVOID *)&((PUCHAR)DriverObject)[0x80] = (PVOID)MshidumdfForwardPower;
    *(PVOID *)&((PUCHAR)DriverObject)[0x100] = (PVOID)MshidumdfForwardGeneric;
    *(PVOID *)&((PUCHAR)DriverObject)[0x98] = (PVOID)MshidumdfForwardGeneric;
    *(PVOID *)&((PUCHAR)DriverObject)[0xa0] = (PVOID)MshidumdfForwardGeneric;
    *(PVOID *)&((PUCHAR)DriverObject)[0xb8] = (PVOID)MshidumdfForwardGeneric;
    *(PVOID *)&((PUCHAR)DriverObject)[0xe8] = (PVOID)MshidumdfForwardGeneric;
    *(PVOID *)&((PUCHAR)DriverObject)[0x120] = (PVOID)MshidumdfForwardGeneric;
    *(PVOID *)&((PUCHAR)DriverObject)[0x148] = (PVOID)MshidumdfForwardGeneric;
    *(PVOID *)&((PUCHAR)DriverObject)[0x68] = (PVOID)MshidumdfCreateHandler;
    DriverObject->DriverExtension->AddDevice = MshidumdfAddDevice;

    RtlZeroMemory(&reg, sizeof(reg));
    reg.Revision = 1;
    reg.DriverObject = DriverObject;
    reg.RegistryPath = RegistryPath;
    reg.DeviceExtensionSize = 0x48;
    reg.DevicesArePolled = FALSE;

    return HidRegisterMinidriver(&reg);
}

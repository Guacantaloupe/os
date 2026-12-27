/*
 * OS Windows-compatibility WDM namespace/symbolic-link fixture (OS-authored).
 * Real PE32+ AMD64 Native image built from MinGW-w64 DDK headers; imports only:
 *   IoCreateDevice, IoDeleteDevice, IoCreateSymbolicLink, IoDeleteSymbolicLink,
 *   IofCompleteRequest.
 *
 * DriverEntry performs in-guest self-checks of collision, nonexistent link,
 * unknown target device name, and invalid link root NTSTATUS codes. If any
 * self-check fails, DriverEntry cleans up and returns STATUS_UNSUCCESSFUL.
 * DriverUnload deletes symbolic link before IoDeleteDevice (except under
 * NAME_LEAK_UNLOAD, used only by the negative leak-rejection gate).
 */

#include <ntddk.h>

#define NS_IOCTL_XOR \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define NS_MAGIC 0x4E53574DU /* 'NSWM' */

typedef struct _NS_DEV_EXT {
    ULONG Magic;
    ULONG OpenCount;
    ULONG IoctlCount;
} NS_DEV_EXT, *PNS_DEV_EXT;

static WCHAR g_dev_name_str[] = L"\\Device\\KimiWdmNs";
static WCHAR g_link_name_str[] = L"\\DosDevices\\KimiWdmNs";
static WCHAR g_dup_link_str[] = L"\\dosdevices\\KIMIWDMNS";
static WCHAR g_missing_link_str[] = L"\\DosDevices\\NoSuchLink999";
static WCHAR g_bad_target_str[] = L"\\Device\\DoesNotExist999";
static WCHAR g_bad_root_str[] = L"\\BadRoot\\KimiWdmNs";

static UNICODE_STRING g_link_us;
static PDEVICE_OBJECT g_ns_device = NULL;

static void ns_fail_stop(void) {
    volatile ULONG *bad = (volatile ULONG *)(ULONG_PTR)0;
    *bad = 0xBAD0BAD0UL;
    for (;;) {
    }
}

static void make_us(PUNICODE_STRING us, WCHAR *buf, USHORT bytes) {
    us->Length = bytes;
    us->MaximumLength = bytes;
    us->Buffer = buf;
}

static VOID ns_complete(PIRP Irp, NTSTATUS status, ULONG_PTR info) {
    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = info;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
}

static NTSTATUS ns_create_close(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PNS_DEV_EXT ext;
    if (!DeviceObject || !Irp) return STATUS_INVALID_PARAMETER;
    ext = (PNS_DEV_EXT)DeviceObject->DeviceExtension;
    if (!ext || ext->Magic != NS_MAGIC) return STATUS_INVALID_DEVICE_REQUEST;
    if (IoGetCurrentIrpStackLocation(Irp)->MajorFunction == IRP_MJ_CREATE)
        ext->OpenCount = ext->OpenCount + 1U;
    ns_complete(Irp, STATUS_SUCCESS, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS ns_ioctl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PIO_STACK_LOCATION stack;
    PNS_DEV_EXT ext;
    ULONG code, ib, ob, i;
    volatile UCHAR *buf;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;

    if (!DeviceObject || !Irp) return STATUS_INVALID_PARAMETER;
    ext = (PNS_DEV_EXT)DeviceObject->DeviceExtension;
    if (!ext || ext->Magic != NS_MAGIC) return STATUS_INVALID_DEVICE_REQUEST;
    ext->IoctlCount = ext->IoctlCount + 1U;
    stack = IoGetCurrentIrpStackLocation(Irp);
    code = stack->Parameters.DeviceIoControl.IoControlCode;
    ib = stack->Parameters.DeviceIoControl.InputBufferLength;
    ob = stack->Parameters.DeviceIoControl.OutputBufferLength;
    buf = (volatile UCHAR *)Irp->AssociatedIrp.SystemBuffer;
    if (code == NS_IOCTL_XOR && ib == 8U && ob >= 8U && buf) {
        for (i = 0; i < 8U; ++i) buf[i] = (UCHAR)(buf[i] ^ 0x3CU);
        status = STATUS_SUCCESS;
        info = 8U;
    }
    ns_complete(Irp, status, info);
    return status;
}

static VOID ns_unload(PDRIVER_OBJECT DriverObject) {
#ifndef NAME_LEAK_UNLOAD
    UNICODE_STRING link = g_link_us;
    NTSTATUS ls = IoDeleteSymbolicLink(&link);
    if (ls != STATUS_SUCCESS) ns_fail_stop();
#else
    /* Deliberately leave the symbolic link in the namespace table to verify
     * runner module_destroy leak rejection. */
#endif
    if (!DriverObject || !DriverObject->DeviceObject) ns_fail_stop();
    for (ULONG i = 0; i < 8U && DriverObject->DeviceObject; ++i) {
        PDEVICE_OBJECT head = DriverObject->DeviceObject;
        IoDeleteDevice(head);
        if (DriverObject->DeviceObject == head) ns_fail_stop();
    }
    if (DriverObject->DeviceObject != NULL) ns_fail_stop();
    g_ns_device = NULL;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    WCHAR probe_link_buf[] = L"\\DosDevices\\ProbeUnusedNs";
    UNICODE_STRING dev_name, dup_us, missing_us, bad_target_us, probe_link_us;
    UNICODE_STRING bad_root_us;
    PDEVICE_OBJECT dev = NULL;
    PNS_DEV_EXT ext;
    NTSTATUS st;
    int self_ok = 1;

    if (!DriverObject) return STATUS_INVALID_PARAMETER;
    (void)RegistryPath;
    make_us(&dev_name, g_dev_name_str, (USHORT)(sizeof(g_dev_name_str) - 2U));
    make_us(&g_link_us, g_link_name_str,
            (USHORT)(sizeof(g_link_name_str) - 2U));
    make_us(&dup_us, g_dup_link_str, (USHORT)(sizeof(g_dup_link_str) - 2U));
    make_us(&missing_us, g_missing_link_str,
            (USHORT)(sizeof(g_missing_link_str) - 2U));
    make_us(&bad_target_us, g_bad_target_str,
            (USHORT)(sizeof(g_bad_target_str) - 2U));
    make_us(&bad_root_us, g_bad_root_str,
            (USHORT)(sizeof(g_bad_root_str) - 2U));
    make_us(&probe_link_us, probe_link_buf,
            (USHORT)(sizeof(probe_link_buf) - 2U));

    st = IoCreateDevice(DriverObject, (ULONG)sizeof(NS_DEV_EXT), &dev_name,
                        FILE_DEVICE_UNKNOWN, 0, FALSE, &dev);
    if (!NT_SUCCESS(st) || !dev) return st;
    ext = (PNS_DEV_EXT)dev->DeviceExtension;
    if (!ext) {
        IoDeleteDevice(dev);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ext->Magic = NS_MAGIC;
    ext->OpenCount = 0;
    ext->IoctlCount = 0;

    st = IoCreateSymbolicLink(&g_link_us, &dev_name);
    if (st != STATUS_SUCCESS) {
        IoDeleteDevice(dev);
        return st;
    }
    /* In-guest semantic checks: each failure leaves no link residue. */
    if (IoCreateSymbolicLink(&dup_us, &dev_name) !=
            (NTSTATUS)0xC0000035UL /* collision */)
        self_ok = 0;
    if (IoDeleteSymbolicLink(&missing_us) !=
            (NTSTATUS)0xC0000034UL /* not found */)
        self_ok = 0;
    if (IoCreateSymbolicLink(&probe_link_us, &bad_target_us) !=
            (NTSTATUS)0xC0000033UL /* invalid target name */)
        self_ok = 0;
    if (IoDeleteSymbolicLink(&probe_link_us) !=
            (NTSTATUS)0xC0000034UL /* failed create left no residue */)
        self_ok = 0;
    if (IoCreateSymbolicLink(&bad_root_us, &dev_name) !=
            (NTSTATUS)0xC0000033UL /* invalid root */)
        self_ok = 0;

    if (!self_ok) {
        IoDeleteSymbolicLink(&g_link_us);
        IoDeleteDevice(dev);
        return STATUS_UNSUCCESSFUL;
    }
    /* Create one unnamed device afterwards so it sits at chain head index 0
     * and the named device is index 1: OPEN_NAMED must resolve by target
     * device identity rather than hardcoding index 0. */
    {
        PDEVICE_OBJECT unnamed = NULL;
        st = IoCreateDevice(DriverObject, 0U, NULL, FILE_DEVICE_UNKNOWN,
                            0U, FALSE, &unnamed);
        if (!NT_SUCCESS(st) || !unnamed) {
            IoDeleteSymbolicLink(&g_link_us);
            IoDeleteDevice(dev);
            return st != STATUS_SUCCESS ? st : STATUS_UNSUCCESSFUL;
        }
    }
    g_ns_device = dev;
    DriverObject->DriverUnload = ns_unload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = ns_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ns_create_close;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = ns_ioctl;
    return STATUS_SUCCESS;
}

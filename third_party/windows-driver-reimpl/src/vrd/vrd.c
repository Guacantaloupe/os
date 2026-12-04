/*
 * vrd.c — Clean-room C reimplementation of Microsoft's VirtualRender driver
 *         (vrd.sys, x64, analyzed from Windows 11 24H2/25H2 shipping binary)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/vrd_analysis.md
 *
 * What the driver is: the WDDM "Virtual Render" registration shim. It does
 * NOT create devices or handle IRPs itself. Instead it:
 *   1. Builds a 0x608-byte DXGK registration table (version 0x11007) full of
 *      callback stubs, with only four real callbacks (alloc/free context,
 *      copy description, plus a return-0).
 *   2. Loads dxgkrnl via ZwLoadDriver (tolerating STATUS_IMAGE_ALREADY_LOADED)
 *      and opens \Device\DxgKrnl with retries (10 x 5ms).
 *   3. Sends dxgkrnl an internal IOCTL (0x230047 on OS >= 6.2, else 0x23003f;
 *      falls back on STATUS_INVALID_DEVICE_REQUEST) which returns an 8-byte
 *      function pointer — dxgkrnl's virtual-render registration entry point.
 *   4. Patches table slot 0x10 with a calling-convention shim and calls that
 *      entry point (DriverObject, RegistryPath, &table).
 *   5. On failure, unloads dxgkrnl again — but only if it loaded it itself.
 *
 * Observed constants:
 *   pool tags 'VRDE' (allocations) and 'Dlmp' (path buffer)
 *   table version 0x11007; accepted versions listed in VrdIsVersionAccepted
 *   shim: forwards stack arg12 into stack position 5, then tail-calls the
 *         original slot-0x10 entry (saved in g_OriginalSlot10)
 */

#include <ddk/ntddk.h>

#ifndef STATUS_REVISION_MISMATCH
#define STATUS_REVISION_MISMATCH ((NTSTATUS)0xC0000059L)
#endif
#ifndef STATUS_IMAGE_ALREADY_LOADED
#define STATUS_IMAGE_ALREADY_LOADED ((NTSTATUS)0xC000010EL)
#endif
#ifndef STATUS_NO_MEMORY
#define STATUS_NO_MEMORY ((NTSTATUS)0xC0000017L)
#endif
#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

#define VRD_POOL_TAG      0x45445256u   /* 'VRDE' observed */
#define VRD_PATH_TAG      0x706D6C44u   /* 'Dlmp' observed */
#define VRD_TABLE_SIZE    0x608
#define VRD_TABLE_VERSION 0x11007u
#define VRD_IOCTL_NEW     0x00230047u   /* OS >= 6.2 */
#define VRD_IOCTL_OLD     0x0023003Fu
#define VRD_OPEN_RETRIES  10
#define VRD_RETRY_DELAY   (-50000LL)    /* 5 ms relative, observed */

/* dxgkrnl registration entry point returned by the IOCTL (8-byte output). */
typedef NTSTATUS (NTAPI *VRD_DXGK_REGISTER)(PDRIVER_OBJECT DriverObject,
                                            PUNICODE_STRING RegistryPath,
                                            PVOID InterfaceTable);

/* The slot-0x10 callback signature actually used (arg5 = out param). */
typedef NTSTATUS (NTAPI *VRD_SLOT10_FN)(PVOID A1, PVOID A2, PVOID A3, PVOID A4, PVOID A5);

static PVOID g_OriginalSlot10 = NULL;   /* observed global 0x5088 */
static const WCHAR VrdDxgKrnlServicePath[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKrnl";
static const WCHAR VrdDxgKrnlDeviceName[] = L"\\Device\\DxgKrnl";

NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

static VOID VrdUnloadDxgKrnl(VOID);

/* ------------------------------------------------------------------ */
/* Registration-table callbacks (exact behaviors from the binary)      */
/* ------------------------------------------------------------------ */

/* slot 0x08: allocate a 0x260-byte context; stores the parent pointer at
 * +0x258 and returns it through arg2. */
static NTSTATUS NTAPI
VrdAllocContext(_In_ PVOID Parent, _Out_ PVOID *OutContext)
{
    PVOID ctx = ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x260, VRD_POOL_TAG);
    if (ctx == NULL) {
        return STATUS_NO_MEMORY;
    }
    *(PVOID *)((UCHAR *)ctx + 0x258) = Parent;
    *OutContext = ctx;
    return STATUS_SUCCESS;
}

/* slot 0x20: free a context. */
static NTSTATUS NTAPI
VrdFreeContext(_In_ PVOID Context)
{
    ExFreePoolWithTag(Context, VRD_POOL_TAG);
    return STATUS_SUCCESS;
}

/* slot 0x10 (original): copies a 0x230-byte description from arg3 into arg1,
 * appends 0x18 bytes from arg2, zeroes *arg5 and one more out dword. */
static NTSTATUS NTAPI
VrdCopyDescription(_In_ PVOID Dest, _In_ PVOID Src2, _In_ PVOID Src3,
                   _Out_ PULONG OutZero1, _Out_ PULONG OutZero2)
{
    RtlCopyMemory(Dest, Src3, 0x230);
    RtlCopyMemory((UCHAR *)Dest + 0x240, (UCHAR *)Src2 + 4, 0x10);
    *(PVOID *)((UCHAR *)Dest + 0x250) = *(PVOID *)((UCHAR *)Src2 + 0x14);
    *OutZero1 = 0;
    *OutZero2 = 0;
    return STATUS_SUCCESS;
}

/* The calling-convention shim installed over slot 0x10 (observed 0x8120):
 * forwards stack argument 12 into stack position 5, then tail-calls the
 * original entry saved in g_OriginalSlot10. */
static NTSTATUS NTAPI
VrdSlot10Shim(PVOID A1, PVOID A2, PVOID A3, PVOID A4,
              PVOID A5, PVOID A6, PVOID A7, PVOID A8,
              PVOID A9, PVOID A10, PVOID A11, PVOID A12)
{
    VRD_SLOT10_FN original = (VRD_SLOT10_FN)g_OriginalSlot10;
    UNREFERENCED_PARAMETER(A5);
    UNREFERENCED_PARAMETER(A6);
    UNREFERENCED_PARAMETER(A7);
    UNREFERENCED_PARAMETER(A8);
    UNREFERENCED_PARAMETER(A9);
    UNREFERENCED_PARAMETER(A10);
    UNREFERENCED_PARAMETER(A11);
    return original(A1, A2, A3, A4, A12);
}

/* Stubs used to fill the table (all observed verbatim). */
static NTSTATUS NTAPI VrdStubNotSupported(void) { return STATUS_NOT_SUPPORTED; }
static void      NTAPI VrdStubVoid(void)        { }
static BOOLEAN   NTAPI VrdStubFalse(void)       { return FALSE; }
static NTSTATUS  NTAPI VrdStubZero(void)        { return STATUS_SUCCESS; }

/* ------------------------------------------------------------------ */
/* dxgkrnl load/open/unload                                            */
/* ------------------------------------------------------------------ */

static PUNICODE_STRING
VrdBuildServicePathString(PUNICODE_STRING Out)
{
    /* Observed: 0x78-byte pooled copy of the service path. */
    PWCHAR buf = (PWCHAR)ExAllocatePoolWithTag(0x401, 0x78, VRD_PATH_TAG);
    if (buf == NULL) {
        return NULL;
    }
    RtlCopyMemory(buf, VrdDxgKrnlServicePath, 0x78);
    Out->Buffer = buf;
    Out->Length = 0x76;
    Out->MaximumLength = 0x78;
    return Out;
}

/* ZwLoadDriver + open \Device\DxgKrnl with retries.
 * Returns STATUS_SUCCESS when we loaded dxgkrnl ourselves,
 * STATUS_IMAGE_ALREADY_LOADED when it was already loaded (device opened),
 * or an error (dxgkrnl unloaded again if we had loaded it). */
static NTSTATUS
VrdLoadAndOpenDxgKrnl(_Out_ PFILE_OBJECT *OutFile, _Out_ PDEVICE_OBJECT *OutDevice)
{
    UNICODE_STRING path;
    UNICODE_STRING deviceName;
    NTSTATUS loadStatus;
    NTSTATUS status = STATUS_NO_MEMORY;
    ULONG attempt;

    if (VrdBuildServicePathString(&path) == NULL) {
        return STATUS_NO_MEMORY;
    }

    loadStatus = ZwLoadDriver(&path);
    ExFreePoolWithTag(path.Buffer, 0);

    if (loadStatus < 0 && loadStatus != STATUS_IMAGE_ALREADY_LOADED) {
        return loadStatus;
    }

    RtlInitUnicodeString(&deviceName, VrdDxgKrnlDeviceName);
    status = STATUS_UNSUCCESSFUL;
    for (attempt = 0; attempt < VRD_OPEN_RETRIES; attempt++) {
        LARGE_INTEGER delay;
        status = IoGetDeviceObjectPointer(&deviceName, GENERIC_ALL,
                                          OutFile, OutDevice);
        if (NT_SUCCESS(status)) {
            break;
        }
        /* Observed: only retry when the load reported ALREADY_LOADED. */
        if (loadStatus != STATUS_IMAGE_ALREADY_LOADED) {
            break;
        }
        delay.QuadPart = VRD_RETRY_DELAY;
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }

    if (!NT_SUCCESS(status)) {
        if (loadStatus != STATUS_IMAGE_ALREADY_LOADED) {
            VrdUnloadDxgKrnl();
        }
        return status;
    }

    return (loadStatus == STATUS_IMAGE_ALREADY_LOADED)
               ? STATUS_IMAGE_ALREADY_LOADED
               : STATUS_SUCCESS;
}

static VOID
VrdUnloadDxgKrnl(VOID)
{
    UNICODE_STRING path;
    if (VrdBuildServicePathString(&path) != NULL) {
        ZwUnloadDriver(&path);
        ExFreePoolWithTag(path.Buffer, 0);
    }
}

/* ------------------------------------------------------------------ */
/* Version-gated IOCTL selection + synchronous internal IOCTL sender   */
/* ------------------------------------------------------------------ */

static NTSTATUS
VrdSelectIoctl(_Out_ PULONG OutCode)
{
    RTL_OSVERSIONINFOW vi;
    NTSTATUS status;

    *OutCode = VRD_IOCTL_OLD;
    RtlZeroMemory(&vi, sizeof(vi));
    vi.dwOSVersionInfoSize = sizeof(vi);
    status = RtlGetVersion(&vi);
    if (NT_SUCCESS(status)) {
        if (vi.dwMajorVersion > 6 ||
            (vi.dwMajorVersion == 6 && vi.dwMinorVersion >= 2)) {
            *OutCode = VRD_IOCTL_NEW;
        }
    }
    return status;
}

/* Sends an internal device-control IOCTL with an 8-byte output buffer and
 * waits for completion; returns the IoStatus.Information (observed 0x801c). */
static NTSTATUS
VrdSendIoctlSync(_In_ PDEVICE_OBJECT DeviceObject, _In_ ULONG IoControlCode,
                 _Out_ PVOID OutBuffer, _Out_ PULONG_PTR OutInformation)
{
    KEVENT event;
    IO_STATUS_BLOCK iosb;
    PIRP irp;
    NTSTATUS status;

    KeInitializeEvent(&event, SynchronizationEvent, FALSE);
    irp = IoBuildDeviceIoControlRequest(IoControlCode, DeviceObject,
                                        NULL, 0,
                                        OutBuffer, sizeof(ULONGLONG),
                                        TRUE, &event, &iosb);
    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = IofCallDriver(DeviceObject, irp);
    if (status == STATUS_PENDING) {
        status = KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        if (status < 0) {
            return status;
        }
        status = iosb.Status;
    }

    if (NT_SUCCESS(status)) {
        *OutInformation = iosb.Information;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Registration                                                        */
/* ------------------------------------------------------------------ */

static BOOLEAN
VrdIsVersionAccepted(_In_ ULONG Version)
{
    /* Observed accept-list (lea/cmp chains in the binary). */
    switch (Version) {
    case 0x1052: case 0x1053:
    case 0x2005:
    case 0x300E:
    case 0x4002: case 0x4003:
    case 0x5023:
    case 0x6003:
    case 0x6010: case 0x6011:
    case 0x700A:
    case 0x8001:
    case 0x9006:
    case 0xA00B:
    case 0xB004:
    case 0xC004:
    case 0xD001:
    case 0xE003:
    case 0xF003:
    case 0x10004:
        return TRUE;
    default:
        return Version >= VRD_TABLE_VERSION;
    }
}

static VOID
VrdBuildInterfaceTable(_Out_ PVOID Table)
{
    /* The binary fills a zeroed 0x608-byte buffer with version + slots. */
    static const struct { ULONG Offset; PVOID Fn; } slots[] = {
        { 0x08, VrdAllocContext },      { 0x10, VrdCopyDescription },
        { 0x18, VrdStubZero },          { 0x20, VrdFreeContext },
        { 0x28, VrdStubNotSupported },  { 0x30, VrdStubFalse },
        { 0x38, VrdStubVoid },          { 0x40, VrdStubNotSupported },
        { 0x48, VrdStubNotSupported },  { 0x50, VrdStubNotSupported },
        { 0x58, VrdStubZero },          { 0x60, VrdStubNotSupported },
        { 0x68, VrdStubVoid },          { 0x70, VrdStubVoid },
        { 0x78, VrdStubNotSupported },  { 0x80, VrdStubVoid },
        { 0x88, VrdStubNotSupported },  { 0x90, VrdStubNotSupported },
        { 0x98, VrdStubNotSupported },  { 0xA0, VrdStubNotSupported },
        { 0xA8, VrdStubNotSupported },  { 0xB0, VrdStubNotSupported },
        { 0xC8, VrdStubNotSupported },  { 0xD0, VrdStubNotSupported },
        { 0xD8, VrdStubNotSupported },  { 0xE0, VrdStubNotSupported },
        { 0x100, VrdStubNotSupported }, { 0x108, VrdStubNotSupported },
        { 0x110, VrdStubNotSupported }, { 0x118, VrdStubNotSupported },
        { 0x120, VrdStubNotSupported }, { 0x180, VrdStubNotSupported },
        { 0x190, VrdStubNotSupported }, { 0x198, VrdStubNotSupported },
        { 0x1A0, VrdStubNotSupported }, { 0x1A8, VrdStubNotSupported },
        { 0x1B0, VrdStubNotSupported }, { 0x1D0, VrdStubNotSupported },
        { 0x1D8, VrdStubNotSupported }, { 0x220, VrdStubNotSupported },
        { 0x240, VrdStubNotSupported }, { 0x248, VrdStubNotSupported },
        { 0x250, VrdStubNotSupported }, { 0x290, VrdStubZero },
        { 0x298, VrdStubNotSupported }, { 0x2B8, VrdStubNotSupported },
        { 0x2D0, VrdStubNotSupported }, { 0x300, VrdStubNotSupported },
        { 0x308, VrdStubNotSupported }, { 0x330, VrdStubVoid },
    };
    ULONG i;

    RtlZeroMemory(Table, VRD_TABLE_SIZE);
    *(PULONG)Table = VRD_TABLE_VERSION;
    for (i = 0; i < ARRAYSIZE(slots); i++) {
        *(PVOID *)((UCHAR *)Table + slots[i].Offset) = slots[i].Fn;
    }
}

static NTSTATUS
VrdRegisterWithDxgKrnl(_In_ PDRIVER_OBJECT DriverObject,
                       _In_ PUNICODE_STRING RegistryPath,
                       _In_ PVOID InterfaceTable)
{
    PFILE_OBJECT fileObject = NULL;
    PDEVICE_OBJECT dxgDevice = NULL;
    BOOLEAN loadedByUs;
    NTSTATUS status;
    ULONG ioctlCode;
    ULONGLONG entryPoint = 0;
    ULONG_PTR information = 0;
    VRD_DXGK_REGISTER registerFn;

    if (DriverObject == NULL || RegistryPath == NULL || InterfaceTable == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    if (!VrdIsVersionAccepted(*(PULONG)InterfaceTable)) {
        return STATUS_REVISION_MISMATCH;
    }

    status = VrdLoadAndOpenDxgKrnl(&fileObject, &dxgDevice);
    if (status < 0 && status != STATUS_IMAGE_ALREADY_LOADED) {
        return status;
    }
    loadedByUs = (status != STATUS_IMAGE_ALREADY_LOADED);

    status = VrdSelectIoctl(&ioctlCode);
    if (status < 0) {
        goto Cleanup;
    }

    for (;;) {
        status = VrdSendIoctlSync(dxgDevice, ioctlCode, &entryPoint, &information);
        if (status != STATUS_INVALID_DEVICE_REQUEST || ioctlCode != VRD_IOCTL_NEW) {
            break;
        }
        ioctlCode = VRD_IOCTL_OLD;   /* observed fallback */
    }
    if (status < 0) {
        goto Cleanup;
    }

    /* Patch slot 0x10 with the calling-convention shim (observed). */
    g_OriginalSlot10 = *(PVOID *)((UCHAR *)InterfaceTable + 0x10);
    *(PVOID *)((UCHAR *)InterfaceTable + 0x10) = VrdSlot10Shim;

    /* Call dxgkrnl's virtual-render registration entry point. */
    registerFn = (VRD_DXGK_REGISTER)(ULONG_PTR)entryPoint;
    status = registerFn(DriverObject, RegistryPath, InterfaceTable);
    goto Done;

Cleanup:
    if (loadedByUs) {
        VrdUnloadDxgKrnl();
    }
Done:
    return status;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UCHAR table[VRD_TABLE_SIZE];

    VrdBuildInterfaceTable(table);
    return VrdRegisterWithDxgKrnl(DriverObject, RegistryPath, table);
}

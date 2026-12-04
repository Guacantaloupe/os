/*
 * mshidkmdf.c - clean-room reimplementation of mshidkmdf.sys contract
 *
 * Pass-through HID to KMDF filter (HIDCLASS minidriver; no WDF despite the
 * name). Black-box only (see analysis/mshidkmdf_analysis.md). No Microsoft
 * code reproduced. Cannot load on DSE-enabled systems (unsigned).
 *
 * Observed contract:
 *   - DriverEntry: rdtsc-variant security cookie; MajorFunction range zeroed;
 *     MF[+0x120]=power dispatch (PoStartNextPowerIrp+stack copy+PoCallDriver);
 *     MF[+0x148]=PNP dispatch (stack copy+IofCallDriver, {0x30,1} descriptor
 *     special-case -> report handler); DriverExtension->AddDevice;
 *     MF[+0x68]=create no-op; HidRegisterMinidriver(Revision=1, ExtSize=0x30,
 *     DevicesArePolled=FALSE).
 *   - AddDevice: HID ext init (fdi=0x10030, HidNotifyPresence hook),
 *     IoAllocateIrp(lowerStackCount+1), new stack MajorFunction=0x81b,
 *     status preset 0xC00000BB, IoForwardIrpSynchronously, IoFreeIrp,
 *     FDO flags btr 7.
 *
 * GAP stubs: IRP-init body (0x13c0), HID report conversion (0x1300).
 */
#include <ntddk.h>
#include <wdm.h>

/* ---- HIDCLASS.SYS (manual declarations) ---- */
typedef struct _HID_MINIDRIVER_REGISTRATION_OBSERVED {
    ULONG Revision;            /* +0x00 = 1 (observed) */
    ULONG pad04;
    PDRIVER_OBJECT DriverObject; /* +0x08 */
    PUNICODE_STRING RegistryPath; /* +0x10 */
    ULONG DeviceExtensionSize; /* +0x18 = 0x30 (observed) */
    BOOLEAN DevicesArePolled;  /* +0x1c = FALSE (observed) */
    UCHAR pad1d[3];
    /* total observed footprint 0x30 */
    ULONG pad20[4];
} HID_MINIDRIVER_REGISTRATION_OBSERVED;

extern NTSTATUS __fastcall HidRegisterMinidriver(HID_MINIDRIVER_REGISTRATION_OBSERVED *);
extern NTSTATUS __fastcall HidNotifyPresence(PDEVICE_OBJECT, BOOLEAN);

/* ---- observed constants ---- */
#define COOKIE_DEFAULT 0x2B992DDFA232ULL
#define FDO_EXT_MAGIC   0x10030   /* fdi+0x00 and new-stack +0x10 (observed) */
#define STACK_STATUS_PRESET ((NTSTATUS)0xC00000BBL)
#define STACK_MJ_OBSERVED 0x81b   /* new-stack MajorFunction word (verbatim) */

static ULONGLONG g_Cookie;            /* 0x4000 */
static ULONGLONG g_CookieComplement;  /* 0x4008 */

/* rdata descriptor pointer target for the new stack (GAP contents) */
static const UCHAR g_StackDescriptor[8] = { 0 }; /* 0x3140 observed ref */

/* ------------------------------------------------------------------ */
/* security cookie, rdtsc variant (observed 0x8044) */
static void MshidInitCookie(void)
{
    ULONGLONG cookie = g_Cookie;
    if (cookie == 0 || cookie == COOKIE_DEFAULT) {
        ULONG lo, hi;
        /* rdtsc reseed: cookie = (tsc ^ &g_Cookie), low word cleared */
        __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
        cookie = (((ULONGLONG)hi << 32) | lo) ^ (ULONG_PTR)&g_Cookie;
        cookie &= ~0xFFFFULL;
        g_Cookie = cookie;
    }
    g_CookieComplement = ~g_Cookie;
}

static void MshidCheckCookie(void)
{
    /* GAP: __security_check_cookie equivalent -> KeBugCheckEx(0xF7,...) */
    if (g_Cookie == 0)
        KeBugCheckEx(0xF7, g_Cookie, 0, 0, 0);
}

/* ------------------------------------------------------------------ */
/* IRP stack copy + forward helpers (observed 0x1070 / 0x10c0 domain) */
static void MshidCopyStack(PVOID dstBase, PIRP Irp)
{
    (void)dstBase;
    /* observed: movups 0x38 bytes from current stack to next stack */
    PIO_STACK_LOCATION src = IoGetCurrentIrpStackLocation(Irp);
    PIO_STACK_LOCATION dst = IoGetNextIrpStackLocation(Irp);
    RtlCopyMemory(dst, src, 0x38);
}

static NTSTATUS NTAPI MshidPowerDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    MshidCopyStack(NULL, Irp);
    PoStartNextPowerIrp(Irp);
    return PoCallDriver(DeviceObject, Irp);
}

static NTSTATUS NTAPI MshidPnpDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    MshidCopyStack(NULL, Irp);
    return IofCallDriver(DeviceObject, Irp);
}

/* HID report descriptor pass-through (observed 0x1300; body GAP) */
static NTSTATUS MshidProcessReportDescriptor(PVOID descriptor)
{
    /* observed: validates {Size==0x30, Version==1, Count@+0x18, Buffer@+0x8},
     * invokes conversion, then zeroes the 0x30-byte descriptor. */
    if (*(PULONG)descriptor != 0x30)
        return STATUS_INVALID_PARAMETER;
    if (*(PUSHORT)((PUCHAR)descriptor + 2) != 1)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(descriptor, 0x30);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* AddDevice (observed PAGE 0x7010) */
static NTSTATUS NTAPI MshidAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT PDO)
{
    PDEVICE_OBJECT fdo;
    PUCHAR fdi;
    PIRP irp;
    CCHAR stackSize;
    NTSTATUS status;

    (void)DriverObject;

    /* fdi = HIDCLASS device extension field at PDO+0x40 -> +0x10 (observed) */
    fdi = (PUCHAR)PDO; /* GAP: exact HID ext layout; constants below observed */
    RtlZeroMemory(fdi + 0x4, 0x18);
    *(PVOID *)(fdi + 0x28) = NULL; /* FDO back-pointer, filled after create */
    *(PULONG)fdi = FDO_EXT_MAGIC;
    *(PVOID *)(fdi + 0x20) = (PVOID)HidNotifyPresence;

    stackSize = (CCHAR)(*(PUCHAR)((PUCHAR)PDO + 0x4c) + 1); /* observed +0x4c count */
    irp = IoAllocateIrp(stackSize, TRUE);
    if (irp == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* GAP: 0x13c0 IRP init body. Observed post-conditions: */
    {
        PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
        stack->MajorFunction = (UCHAR)STACK_MJ_OBSERVED;
        stack->Parameters.DeviceIoControl.IoControlCode = FDO_EXT_MAGIC;
        *(PVOID *)&stack->Parameters.Others.Argument4 = (PVOID)g_StackDescriptor;
        *(PNTSTATUS)((PUCHAR)stack + 0x30) = STACK_STATUS_PRESET;
        stack->Context = fdi;
    }

    status = IoForwardIrpSynchronously((PDEVICE_OBJECT)fdi, irp); /* observed shape */
    IoFreeIrp(irp);

    /* FDO Flags btr 7 (~DO_EXCLUSIVE bit, observed) */
    fdo = *(PDEVICE_OBJECT *)(fdi + 0x28);
    if (fdo != NULL) {
        fdo->Flags &= ~0x80;
        if (fdo->DeviceExtension != NULL)
            *(PUCHAR)((PUCHAR)fdo->DeviceExtension + 0x30) = 0;
    }
    (void)MshidProcessReportDescriptor;
    return status;
}

/* ------------------------------------------------------------------ */
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    HID_MINIDRIVER_REGISTRATION_OBSERVED reg;

    MshidInitCookie();
    MshidCheckCookie();

    /* zero MajorFunction range +0x70..+0x150 (observed rep stos) */
    RtlZeroMemory((PUCHAR)DriverObject + 0x70, 0x1C * sizeof(PVOID));

    /* observed MF wiring (offsets verbatim) */
    *(PVOID *)&((PUCHAR)DriverObject)[0x120] = (PVOID)MshidPowerDispatch;
    *(PVOID *)&((PUCHAR)DriverObject)[0x148] = (PVOID)MshidPnpDispatch;
    *(PVOID *)&((PUCHAR)DriverObject)[0x68] = (PVOID)MshidPnpDispatch; /* create no-op 0x71f0 */
    DriverObject->DriverExtension->AddDevice = MshidAddDevice;

    RtlZeroMemory(&reg, sizeof(reg));
    reg.Revision = 1;
    reg.DriverObject = DriverObject;
    reg.RegistryPath = RegistryPath;
    reg.DeviceExtensionSize = 0x30;
    reg.DevicesArePolled = FALSE;

    return HidRegisterMinidriver(&reg);
}

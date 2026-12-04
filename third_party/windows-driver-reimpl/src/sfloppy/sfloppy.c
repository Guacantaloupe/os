/*
 * sfloppy.c - clean-room reimplementation of sfloppy.sys behavioral contract
 *
 * SCSI Floppy class driver (CLASSPNP client). Written from black-box analysis
 * only (see analysis/sfloppy_analysis.md). No Microsoft code reproduced.
 * Cannot load on DSE-enabled systems (unsigned).
 *
 * Observed contract:
 *   - DriverEntry: security-cookie init, then ClassInitialize with a 0x188-byte
 *     CLASS_INIT_DATA built at the observed offsets (FdoExt 0x4D8, PdoExt 7,
 *     Error 0x1650, AddDevice 0x1A10, DeviceControl 0x1110, StartIo 0x19E0,
 *     PAGE callbacks 0x8B30/0x8870/0x8A20/0x8D70).
 *   - Device naming \Device\Floppy%u + \ArcName\scsi(...)/multi(...) fdisk.
 *   - Pool tag 'SFop' observed on the dispatch allocation path.
 *
 * GAP stubs: SRB bodies, mode page/density tables (rdata 0x46a0), removal/
 * power sub-flow bookkeeping.
 */
#include <ntddk.h>
#include <wdm.h>
#include <stdarg.h>
#include <stdio.h>

/* ---- CLASSPNP.SYS (manual declarations) ---- */
typedef struct _CLASS_INIT_DATA_OBSERVED {
    ULONG  Size;                 /* +0x00 = 0x188 (observed) */
    ULONG  pad04;
    ULONG  FdoExtensionSize;     /* +0x08 = 0x4D8 (observed) */
    ULONG  PdoExtensionSize;     /* +0x0C = 7 (observed) */
    ULONG  pad10;
    ULONG  DataField14;          /* +0x14 = 5 (observed) */
    PVOID  Callback18;           /* +0x18 = 0x1770 (observed) */
    PVOID  StartIo;              /* +0x20 = 0x19E0 (observed, probable) */
    PVOID  DeviceControl;        /* +0x28 = 0x1110 (observed, probable) */
    PVOID  pad30;
    PVOID  pad38;
    PVOID  ClassError;           /* +0x40 = 0x1650 (observed) */
    PVOID  Callback48;           /* +0x48 = 0x8B30 (observed, PAGE) */
    ULONG64 pad50;
    PVOID  AddDevice;            /* +0x60 = 0x1A10 (observed, probable) */
    ULONG64 pad68;
    ULONG64 pad70;
    ULONG64 pad78;
    ULONG64 pad80;
    ULONG64 pad88;
    ULONG64 pad90;
    ULONG64 pad98;
    ULONG64 padA0;
    ULONG64 padA8;
    ULONG64 padB0;
    ULONG64 padB8;
    ULONG64 padC0;
    ULONG64 padC8;
    ULONG64 padD0;
    ULONG64 padD8;
    ULONG64 padE0;
    ULONG64 padE8;
    ULONG64 padF0;
    ULONG64 padF8;
    ULONG64 pad100;
    ULONG64 pad108;
    ULONG64 pad110;
    ULONG64 pad118;
    ULONG64 pad120;
    ULONG64 pad128;
    ULONG64 pad130;
    ULONG64 pad138;
    ULONG64 pad140;
    ULONG64 pad148;
    PVOID  Callback158;          /* +0x158 = 0x8870 (observed, PAGE) */
    ULONG64 pad160;
    ULONG64 pad168;
    ULONG64 pad170;
    PVOID  Callback178;          /* +0x178 = 0x8D70 (observed, PAGE) */
} CLASS_INIT_DATA_OBSERVED;      /* total 0x188 (observed) */

extern NTSTATUS __fastcall ClassInitialize(PDRIVER_OBJECT, PUNICODE_STRING, const CLASS_INIT_DATA_OBSERVED *);
extern NTSTATUS __fastcall ClassCreateDeviceObject(PDRIVER_OBJECT, PVOID, PVOID, BOOLEAN, PDEVICE_OBJECT *);
extern NTSTATUS __fastcall ClassClaimDevice(PDEVICE_OBJECT, BOOLEAN);
extern void     __fastcall ClassInitializeSrbLookasideList(PVOID, ULONG);
extern NTSTATUS __fastcall ClassInitializeMediaChangeDetection(PVOID, PVOID);
extern NTSTATUS __fastcall ClassSendSrbSynchronous(PVOID, PVOID, PVOID, ULONG, BOOLEAN);
extern NTSTATUS __fastcall ClassSendSrbAsynchronous(PVOID, PVOID, PVOID, PVOID);
extern NTSTATUS __fastcall ClassDeviceControl(PDEVICE_OBJECT, PIRP);
extern void     __fastcall ClassCompleteRequest(PDEVICE_OBJECT, PIRP, CCHAR);
extern NTSTATUS __fastcall ClassQueryTimeOutRegistryValue(PUNICODE_STRING);

/* ---- observed constants ---- */
#define FDO_EXT_SIZE 0x4D8
#define PDO_EXT_SIZE 7
#define POOL_TAG_SFOP ((ULONG)0x704F4653UL)   /* 'SFop' little-endian, observed */
static const WCHAR kDeviceNameFmt[] = L"\\Device\\Floppy%u";
static const WCHAR kArcScsiFmt[] = L"\\ArcName\\scsi(%u)disk(%u)fdisk(%u)";
static const WCHAR kArcMultiFmt[] = L"\\ArcName\\multi(%u)disk(%u)fdisk(%u)";

/* ------------------------------------------------------------------ */
/* 0x1110 DeviceControl (observed): media-change aware IRP_MJ_DEVICE_CONTROL
 * dispatch; unsupported codes forward to ClassDeviceControl. Body GAP. */
static NTSTATUS NTAPI SfloppyDeviceControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    (void)DeviceObject;
    /* GAP: media-change detection interlock + ioctl table. */
    return ClassDeviceControl(DeviceObject, Irp);
}

/* ------------------------------------------------------------------ */
/* 0x1650 ClassError (observed): formats error log via _vsnprintf. GAP. */
static void NTAPI SfloppyError(PVOID DeviceObject, PVOID SrbStatus, PVOID *Message)
{
    (void)DeviceObject;
    (void)SrbStatus;
    (void)Message;
}

/* ------------------------------------------------------------------ */
/* 0x1770 (observed): read/write verification path — synchronous FSD
 * request down the stack. GAP. */
static NTSTATUS NTAPI SfloppyCallback18(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIRP verifyIrp;
    KEVENT event;
    IO_STATUS_BLOCK ioStatus;

    KeInitializeEvent(&event, SynchronizationEvent, FALSE);
    (void)DeviceObject;
    (void)Irp;
    verifyIrp = IoBuildSynchronousFsdRequest(IRP_MJ_READ, DeviceObject, NULL, 0,
                                             NULL, &event, &ioStatus);
    if (verifyIrp == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    /* GAP: sector addressing from device extension, error/verify device set */
    IoSetHardErrorOrVerifyDevice(verifyIrp, DeviceObject);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* 0x19E0 StartIo (observed): builds SRB, sends synchronously. GAP. */
static void NTAPI SfloppyStartIo(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    (void)DeviceObject;
    (void)Irp;
    /* GAP: SRB construction + ClassSendSrbSynchronous + completion. */
}

/* ------------------------------------------------------------------ */
/* 0x1A10 AddDevice (observed): ClassCreateDeviceObject + lookaside +
 * interface registration + symbolic link + claim + attach. */
static NTSTATUS NTAPI SfloppyAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT fdo = NULL;
    NTSTATUS status;
    UNICODE_STRING name;
    WCHAR nameBuf[32];

    status = ClassCreateDeviceObject(DriverObject, NULL, Pdo, FALSE, &fdo);
    if (!NT_SUCCESS(status))
        return status;

    ClassInitializeSrbLookasideList(fdo->DeviceExtension, POOL_TAG_SFOP);
    ClassInitializeMediaChangeDetection(fdo->DeviceExtension, NULL);
    (void)ClassClaimDevice(Pdo, TRUE);
    (void)IoAttachDeviceToDeviceStack(fdo, Pdo);

    /* observed naming: \Device\Floppy%u */
    _snwprintf(nameBuf, 32, kDeviceNameFmt, 0);
    RtlInitUnicodeString(&name, nameBuf);
    (void)IoCreateSymbolicLink(&name, &name);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* PAGE 0x8B30 / 0x8870 / 0x8A20 / 0x8D70 (observed hooks; bodies GAP) */
static NTSTATUS NTAPI SfloppyCallback48(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    (void)DeviceObject; (void)Irp;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI SfloppyCallback158(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    (void)DeviceObject; (void)Irp;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI SfloppyCallback178(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    (void)DeviceObject; (void)Irp;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI SfloppyCallback8A20(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    /* observed: IoSetDeviceInterfaceState + ExFreePoolWithTag in path */
    IoSetDeviceInterfaceState(NULL, FALSE);
    (void)DeviceObject; (void)Irp;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* security-cookie equivalent of observed 0xa044 */
static ULONGLONG g_Cookie;
static ULONGLONG g_CookieComplement;

static void SfloppyInitCookie(void)
{
    g_Cookie = 0x2B992DDFA232ULL;   /* observed default */
    g_CookieComplement = ~g_Cookie;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    CLASS_INIT_DATA_OBSERVED initData;

    SfloppyInitCookie();
    (void)g_Cookie;
    (void)g_CookieComplement;

    RtlZeroMemory(&initData, sizeof(initData));
    initData.Size = sizeof(initData);            /* 0x188 observed */
    initData.FdoExtensionSize = FDO_EXT_SIZE;    /* 0x4D8 observed */
    initData.PdoExtensionSize = PDO_EXT_SIZE;    /* 7 observed */
    initData.DataField14 = 5;                    /* observed */
    initData.Callback18 = SfloppyCallback18;     /* 0x1770 */
    initData.StartIo = SfloppyStartIo;           /* 0x19E0 */
    initData.DeviceControl = SfloppyDeviceControl; /* 0x1110 */
    initData.ClassError = SfloppyError;          /* 0x1650 */
    initData.Callback48 = SfloppyCallback48;     /* 0x8B30 */
    initData.AddDevice = SfloppyAddDevice;       /* 0x1A10 */
    initData.Callback158 = SfloppyCallback158;   /* 0x8870 */
    initData.Callback178 = SfloppyCallback178;   /* 0x8D70 */

    /* observed string artifacts kept referenced */
    (void)kArcScsiFmt;
    (void)kArcMultiFmt;
    (void)SfloppyCallback8A20;

    return ClassInitialize(DriverObject, RegistryPath, &initData);
}
